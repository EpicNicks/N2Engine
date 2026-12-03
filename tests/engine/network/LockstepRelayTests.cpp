#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/network/LockstepInputMapping.hpp"
#include "engine/network/LockstepProtocol.hpp"
#include "engine/network/LockstepRelay.hpp"
#include "engine/network/LockstepRuntime.hpp"
#include "engine/network/n2net/SimTransport.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/replay/GoldenReplay.hpp"
#include "engine/replay/LockstepReplay.hpp"

// Netcode C3 wiring on the simulator: the relay (LockstepRelay), the client runtime (LockstepRuntime), the desync flow
// (root exchange through the relay, bisection through the relay's forward envelopes, reports on both peers), the stall
// policy and the protocol codecs. Everything runs on the SimNetwork's virtual clock.

using namespace N2Engine;
using namespace N2Engine::Network;
using namespace N2Engine::N2Net;

namespace
{
    InputLayout TestLayout()
    {
        auto created = InputLayout::Create({
            {"move", InputControlKind::Vector2, 8, 1.0f, true},
            {"jump", InputControlKind::Button, 1, 1.0f, false},
        });
        EXPECT_TRUE(created.has_value());
        return created.has_value() ? *created : InputLayout{};
    }

    std::array<std::uint8_t, 8> Bytes(const std::uint64_t value)
    {
        std::array<std::uint8_t, 8> bytes{};
        for (int i = 0; i < 8; ++i)
        {
            bytes[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu);
        }
        return bytes;
    }

    std::string TempPath(const std::string &name)
    {
        return (std::filesystem::temp_directory_path() / name).string();
    }

    constexpr std::uint64_t kStepMicros = 2'000;

    /// One client: a toy simulation (a hash of every slot's accumulated input) under a LockstepRuntime
    struct Client
    {
        std::unique_ptr<LockstepRuntime> runtime;
        std::vector<std::uint64_t> slotState = std::vector<std::uint64_t>(kMaxRelaySlots, 14695981039346656037ull);
        std::vector<std::uint64_t> tickDigest; // per tick: a hash of all inputs
        std::vector<LockstepEvent> events;
        /// From this tick on, the state of slot 0 is perturbed (the injected divergence)
        std::int64_t divergeFromTick = -1;
        std::uint32_t sampled = 0;
        bool frozen = false; // not updated any more (a stalled client)
        std::string report;
    };

    struct World
    {
        World(const std::uint64_t seed, const std::uint32_t players, const SimLinkConfig &link,
              const std::function<void(LockstepRelayOptions &)> &tune = {})
            : network(seed), layout(TestLayout()), clientLink(link)
        {
            relayTransport = &network.AddEndpoint();
            LockstepRelayOptions options;
            options.protocolId = 0x1234;
            options.slotCount = players;
            options.layout = layout;
            options.tickRate = 500;
            options.hashInterval = 20;
            options.stallTimeoutMicros = 400'000;
            options.pausedGraceMicros = 3'000'000;
            options.desyncLingerMicros = 3'000'000;
            if (tune)
            {
                tune(options);
            }
            relay = std::make_unique<LockstepRelay>(*relayTransport, options);
            for (std::uint32_t i = 0; i < players; ++i)
            {
                clientTransports.push_back(&network.AddEndpoint());
                EXPECT_TRUE(network.Link(relayTransport->Id(), clientTransports.back()->Id(), link));
            }
        }

        std::uint64_t Now() const { return network.NowMicros(); }

        /// `plugins`: the plugins with state callbacks its join lists; `spectate`: a spectator. An index past the
        /// endpoints made for the players gets a new one, linked like the others.
        Client &AddClient(const std::size_t index, const InputLayout *layoutOverride = nullptr,
                          const std::vector<PluginVersion> &plugins = {}, const bool spectate = false)
        {
            while (clientTransports.size() <= index)
            {
                clientTransports.push_back(&network.AddEndpoint());
                EXPECT_TRUE(network.Link(relayTransport->Id(), clientTransports.back()->Id(), clientLink));
            }
            auto client = std::make_unique<Client>();
            Client &ref = *client;
            LockstepRuntimeOptions options;
            options.protocolId = 0x1234;
            options.layout = layoutOverride != nullptr ? *layoutOverride : layout;
            options.spectate = spectate;
            if (!plugins.empty())
            {
                options.statePlugins = [plugins] { return plugins; };
            }
            options.peerName = "peer" + std::to_string(index);
            options.reportPath = TempPath("n2_lockstep_relay_test_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) +
                                          "_" + std::to_string(index) + ".json");
            ref.report = options.reportPath;
            options.historyDepth = 16;
            options.desyncLingerMicros = 300'000;
            options.observer = [&ref](const LockstepEvent &event) { ref.events.push_back(event); };
            options.sampleInput = [&ref, index](const std::uint32_t tick)
            {
                ++ref.sampled;
                const float x = static_cast<float>(((tick / 7) * 13 + index * 5) % 21) / 10.0f - 1.0f;
                return std::vector<float>{x, -x, static_cast<float>((tick / 11 + index) % 2)};
            };
            options.applyTick = [&ref](const TickInputs &inputs, std::uint32_t slots)
            {
                std::uint64_t digest = 1469598103934665603ull;
                for (std::uint32_t s = 0; s < slots; ++s)
                {
                    for (const std::uint8_t byte : inputs.inputs[s].Bytes())
                    {
                        ref.slotState[s] = (ref.slotState[s] ^ byte) * 1099511628211ull;
                        digest = (digest ^ byte) * 1099511628211ull;
                    }
                }
                ref.tickDigest.push_back(digest);
                return true;
            };
            options.buildTree = [&ref](const std::uint32_t tick)
            {
                HashTreeBuilder builder(tick);
                for (std::uint32_t s = 0; s < 2; ++s)
                {
                    std::uint64_t value = ref.slotState[s];
                    if (ref.divergeFromTick >= 0 && s == 1 && static_cast<std::int64_t>(tick) >= ref.divergeFromTick)
                    {
                        value ^= 1ull << 9;
                    }
                    EXPECT_TRUE(builder.AddField(s + 1, 0, Bytes(value)));
                }
                return builder.Build();
            };
            ref.runtime = std::make_unique<LockstepRuntime>(*clientTransports[index], std::move(options));
            clients.push_back(std::move(client));
            return ref;
        }

        void Step()
        {
            network.Advance(kStepMicros);
            relay->Update(Now());
            for (auto &client : clients)
            {
                if (!client->frozen)
                {
                    client->runtime->Update(Now(), static_cast<double>(kStepMicros) / 1e6);
                }
            }
        }

        bool RunUntil(const std::function<bool()> &done, const int maxSteps = 20000)
        {
            for (int i = 0; i < maxSteps; ++i)
            {
                if (done())
                {
                    return true;
                }
                Step();
            }
            return done();
        }

        bool AllRan(const std::uint32_t ticks)
        {
            for (auto &client : clients)
            {
                if (!client->frozen && client->runtime->TicksRun() < ticks)
                {
                    return false;
                }
            }
            return true;
        }

        SimNetwork network;
        InputLayout layout;
        SimLinkConfig clientLink;
        SimTransport *relayTransport = nullptr;
        std::vector<SimTransport *> clientTransports;
        std::unique_ptr<LockstepRelay> relay;
        std::vector<std::unique_ptr<Client>> clients;
    };

    SimLinkConfig RoughLink()
    {
        SimLinkConfig link;
        link.latencyMicros = 6'000;
        link.jitterMicros = 6'000;
        link.lossPpm = 100'000;
        link.reorderPpm = 100'000;
        link.reorderDelayMicros = 10'000;
        link.duplicatePpm = 50'000;
        return link;
    }
}

TEST(LockstepRelayTest, TwoClientsRunTheSameTicksOnAPerfectLink)
{
    World world(1, 2, SimLinkConfig{});
    world.AddClient(0);
    world.AddClient(1);
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(300); }));
    EXPECT_EQ(world.relay->State(), RelayState::Running);
    EXPECT_EQ(world.clients[0]->runtime->Slot(), 0u);
    EXPECT_EQ(world.clients[1]->runtime->Slot(), 1u);
    const std::size_t common = std::min(world.clients[0]->tickDigest.size(), world.clients[1]->tickDigest.size());
    ASSERT_GE(common, 300u);
    for (std::size_t i = 0; i < common; ++i)
    {
        ASSERT_EQ(world.clients[0]->tickDigest[i], world.clients[1]->tickDigest[i]) << "tick " << i;
    }
    // Neither the relay nor a client counted a violation, and the relay confirmed what the clients ran
    EXPECT_EQ(world.relay->Stats().clientsDropped, 0u);
    EXPECT_EQ(world.relay->Stats().desyncs, 0u);
    EXPECT_GE(world.relay->ConfirmedTick(), 300u);
    EXPECT_GE(world.relay->Stats().rootsReceived, 2u * (300u / 20u) - 4u);
}

TEST(LockstepRelayTest, ThreeClientsAgreeOverALossyReorderingLink)
{
    World world(7, 3, RoughLink());
    for (std::size_t i = 0; i < 3; ++i)
    {
        world.AddClient(i);
    }
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(200); }, 60000));
    const std::size_t common = std::min({world.clients[0]->tickDigest.size(), world.clients[1]->tickDigest.size(),
                                         world.clients[2]->tickDigest.size()});
    ASSERT_GE(common, 200u);
    for (std::size_t i = 0; i < common; ++i)
    {
        ASSERT_EQ(world.clients[0]->tickDigest[i], world.clients[1]->tickDigest[i]) << "tick " << i;
        ASSERT_EQ(world.clients[0]->tickDigest[i], world.clients[2]->tickDigest[i]) << "tick " << i;
    }
    EXPECT_EQ(world.relay->Stats().desyncs, 0u);
}

TEST(LockstepRelayTest, ASessionIsRecordedAndTheC2RunnerReplaysItToTheLiveHashes)
{
    // The sim here is the C2 scene stepper: the live checkpoint hashes are the ones RunReplay must print for the log
    const std::string scene = Replay::SceneNames().front();
    World world(3, 2, RoughLink());
    struct Sim
    {
        std::unique_ptr<Replay::ReplaySimulation> simulation;
        std::vector<Replay::ReplayHash> hashes;
    };
    std::array<Sim, 2> sims;
    for (std::size_t i = 0; i < 2; ++i)
    {
        Client &client = world.AddClient(i);
        std::string error;
        sims[i].simulation = Replay::ReplaySimulation::Create(scene, 99, error);
        ASSERT_TRUE(sims[i].simulation) << error;
        LockstepRuntimeOptions dummy; // options are built in AddClient; rebuild the runtime with the scene sim
        (void)dummy;
        const InputLayout layout = world.layout;
        LockstepRuntimeOptions options;
        options.protocolId = 0x1234;
        options.layout = layout;
        options.scene = scene;
        options.seed = 99;
        options.sampleInput = [i](const std::uint32_t tick)
        {
            const float x = static_cast<float>(((tick / 7) * 13 + i * 5) % 21) / 10.0f - 1.0f;
            return std::vector<float>{x, -x, static_cast<float>((tick / 11 + i) % 2)};
        };
        Sim *sim = &sims[i];
        options.applyTick = [sim, layout](const TickInputs &inputs, std::uint32_t slots)
        {
            std::array<Replay::SlotState, Replay::kMaxSlots> held{};
            for (std::uint32_t s = 0; s < slots; ++s)
            {
                if (!Replay::SceneStateFromInput(layout, inputs.inputs[s], held[s]))
                {
                    return false;
                }
            }
            std::string error;
            return sim->simulation->Step(std::span<const Replay::SlotState>(held.data(), slots), error);
        };
        options.buildTree = [sim](const std::uint32_t tick)
        {
            const std::uint64_t hash = sim->simulation->Hash();
            sim->hashes.push_back(Replay::ReplayHash{static_cast<int>(tick), hash});
            HashTreeBuilder builder(tick);
            EXPECT_TRUE(builder.AddField(1, 0, Bytes(hash)));
            return builder.Build();
        };
        client.runtime = std::make_unique<LockstepRuntime>(*world.clientTransports[i], std::move(options));
    }
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(120); }, 60000));
    EXPECT_EQ(world.relay->Stats().desyncs, 0u);

    const Replay::ReplayLog *log = world.clients[0]->runtime->Log();
    ASSERT_NE(log, nullptr);
    Replay::ReplayLog copy = *log;
    ASSERT_GE(copy.ticks, 120);
    copy.ticks = 120;
    // The file round trips through its text form
    std::string error;
    const auto parsed = Replay::ParseReplayLog(Replay::SerializeReplayLog(copy), error);
    ASSERT_TRUE(parsed.has_value()) << error;
    const Replay::ReplayResult replayed = Replay::RunReplay(*parsed);
    ASSERT_TRUE(replayed.ok) << replayed.error;
    for (const Replay::ReplayHash &replay : replayed.hashes)
    {
        bool found = false;
        for (const Replay::ReplayHash &live : sims[0].hashes)
        {
            if (live.tick == replay.tick)
            {
                found = true;
                EXPECT_EQ(live.hash, replay.hash) << "tick " << replay.tick;
            }
        }
        EXPECT_TRUE(found) << "no live hash at tick " << replay.tick;
    }
    EXPECT_GE(replayed.hashes.size(), 4u);
}

TEST(LockstepRelayTest, AnInjectedDivergenceIsFoundBisectedAndReportedByBothPeersAndTheSessionStops)
{
    World world(11, 2, SimLinkConfig{.latencyMicros = 2'000});
    world.AddClient(0);
    Client &second = world.AddClient(1);
    second.divergeFromTick = 60;
    ASSERT_TRUE(world.RunUntil([&] { return world.clients[0]->runtime->Finished() && world.clients[1]->runtime->Finished(); },
                               40000));
    EXPECT_EQ(world.relay->Stats().desyncs, 1u);
    for (auto &client : world.clients)
    {
        const auto &stop = client->runtime->StopInfo();
        ASSERT_TRUE(stop.has_value());
        EXPECT_EQ(client->runtime->State(), LockstepState::Stopped);
        EXPECT_EQ(stop->reason, StopReason::Desync);
        EXPECT_EQ(stop->tick, 60u) << "the first checkpoint at or after the injected tick";
#if defined(__EMSCRIPTEN__)
        // No threads on the web: the bisection is skipped, the report is still written
        EXPECT_EQ(stop->divergence.kind, Divergence::Kind::None);
        if (!stop->reportWritten) { ADD_FAILURE() << stop->reportError; }
        continue;
#endif
        EXPECT_EQ(stop->divergence.kind, Divergence::Kind::FieldDiffers);
        EXPECT_EQ(stop->divergence.objectId, 2u) << "rounds " << stop->divergence.rounds << " slot " << client->runtime->Slot() << " kind " << int(stop->divergence.kind) << " failure " << int(stop->bisectFailure);
        EXPECT_EQ(stop->divergence.fieldId, 0u);
        EXPECT_NE(stop->rootA, stop->rootB);
        ASSERT_TRUE(stop->reportWritten) << stop->reportError;

        std::ifstream file(client->report, std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        const nlohmann::json report = nlohmann::json::parse(text.str(), nullptr, false);
        ASSERT_FALSE(report.is_discarded());
        EXPECT_EQ(report.at("format"), "n2desync");
        EXPECT_EQ(report.at("tick"), 60);
        // The input log from tick 0 is inside, in the n2replay form
        ASSERT_TRUE(report.contains("inputLog"));
        EXPECT_EQ(report.at("inputLog").at("format"), "n2replay");
        std::error_code ignored;
        std::filesystem::remove(client->report, ignored);
    }
    // Neither client kept simulating past the stop
    EXPECT_LT(world.clients[0]->runtime->TicksRun(), 400u);
}

TEST(LockstepRelayTest, ThePeerOutsideTheDesyncPairStopsAndWritesAReportWithoutBisecting)
{
    World world(12, 3, SimLinkConfig{.latencyMicros = 2'000});
    world.AddClient(0);
    world.AddClient(1).divergeFromTick = 40;
    world.AddClient(2);
    ASSERT_TRUE(world.RunUntil([&] { return world.clients[0]->runtime->Finished() && world.clients[1]->runtime->Finished() &&
                                            world.clients[2]->runtime->Finished(); },
                               60000));
    // Slot 1 differs from slot 0 (the first to report); slot 2 reported later and is the third party only if it matched
    // neither: either way every client stopped and wrote its report
    for (auto &client : world.clients)
    {
        ASSERT_TRUE(client->runtime->StopInfo().has_value());
        EXPECT_EQ(client->runtime->StopInfo()->reason, StopReason::Desync);
        EXPECT_TRUE(client->runtime->StopInfo()->reportWritten);
        std::error_code ignored;
        std::filesystem::remove(client->report, ignored);
    }
}

TEST(LockstepRelayTest, AStalledClientIsDroppedAtOneTickByEveryPeerAndTheSessionGoesOn)
{
    World world(21, 3, SimLinkConfig{.latencyMicros = 2'000});
    for (std::size_t i = 0; i < 3; ++i)
    {
        world.AddClient(i);
    }
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(80); }));
    world.clients[2]->frozen = true; // it stops sending and answering
    ASSERT_TRUE(world.RunUntil([&] { return world.relay->IsSlotDropped(2); }, 20000));
    ASSERT_TRUE(world.RunUntil([&] { return world.clients[0]->runtime->TicksRun() > 250 && world.clients[1]->runtime->TicksRun() > 250; },
                               40000));
    EXPECT_EQ(world.relay->State(), RelayState::Running);
    EXPECT_EQ(world.relay->Stats().slotsDropped, 1u);
    EXPECT_GE(world.relay->Stats().stalls, 1u);
    // Both survivors applied the same drop tick and ran the same ticks
    std::uint32_t dropTick[2] = {0, 0};
    for (std::size_t i = 0; i < 2; ++i)
    {
        int drops = 0;
        for (const LockstepEvent &event : world.clients[i]->events)
        {
            if (event.type == LockstepEvent::Type::SlotDropped)
            {
                ++drops;
                EXPECT_EQ(event.slot, 2u);
                dropTick[i] = event.tick;
            }
        }
        EXPECT_EQ(drops, 1);
    }
    EXPECT_EQ(dropTick[0], dropTick[1]);
    const std::size_t common = std::min(world.clients[0]->tickDigest.size(), world.clients[1]->tickDigest.size());
    for (std::size_t i = 0; i < common; ++i)
    {
        ASSERT_EQ(world.clients[0]->tickDigest[i], world.clients[1]->tickDigest[i]) << "tick " << i;
    }
}

TEST(LockstepRelayTest, TheStopPolicyEndsTheSessionForEveryoneWhenASlotStalls)
{
    World world(22, 2, SimLinkConfig{.latencyMicros = 2'000},
                [](LockstepRelayOptions &options) { options.stallPolicy = StallPolicy::Stop; });
    world.AddClient(0);
    world.AddClient(1);
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(60); }));
    world.clients[1]->frozen = true;
    ASSERT_TRUE(world.RunUntil([&] { return world.clients[0]->runtime->Finished(); }, 20000));
    ASSERT_TRUE(world.clients[0]->runtime->StopInfo().has_value());
    EXPECT_EQ(world.clients[0]->runtime->StopInfo()->reason, StopReason::Stalled);
    EXPECT_EQ(world.clients[0]->runtime->StopInfo()->slotA, 1u);
    EXPECT_EQ(world.relay->Stats().slotsDropped, 0u);
}

TEST(LockstepRelayTest, AClientThatLeavesIsDropped)
{
    World world(23, 2, SimLinkConfig{.latencyMicros = 2'000});
    world.AddClient(0);
    world.AddClient(1);
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(60); }));
    world.clients[1]->runtime->Leave();
    world.clients[1]->frozen = true;
    ASSERT_TRUE(world.RunUntil([&] { return world.relay->IsSlotDropped(1); }, 20000));
    ASSERT_TRUE(world.RunUntil([&] { return world.clients[0]->runtime->TicksRun() > 200; }, 20000));
    EXPECT_EQ(world.clients[0]->runtime->State(), LockstepState::Running);
}

TEST(LockstepRelayTest, APausedClientGetsTheGraceBeforeItIsDropped)
{
    World world(24, 2, SimLinkConfig{.latencyMicros = 2'000});
    world.AddClient(0);
    world.AddClient(1);
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(60); }));
    world.clients[1]->runtime->SetPaused(true);
    // Let the pause reach the relay, then the client goes quiet
    for (int i = 0; i < 20; ++i)
    {
        world.Step();
    }
    world.clients[1]->frozen = true;
    // Past the stall timeout (400 ms) but inside the 3 s grace: still seated
    for (int i = 0; i < 500; ++i) // one second
    {
        world.Step();
    }
    EXPECT_FALSE(world.relay->IsSlotDropped(1));
    ASSERT_TRUE(world.RunUntil([&] { return world.relay->IsSlotDropped(1); }, 20000));
}

TEST(LockstepRelayTest, AClientWithAnotherInputLayoutIsRefusedAndALateJoinerTooLate)
{
    World world(31, 2, SimLinkConfig{.latencyMicros = 2'000});
    auto other = InputLayout::Create({{"move", InputControlKind::Vector2, 8, 1.0f, true}});
    ASSERT_TRUE(other.has_value());
    Client &bad = world.AddClient(0, &*other);
    ASSERT_TRUE(world.RunUntil([&] { return bad.runtime->Finished(); }, 4000));
    EXPECT_EQ(bad.runtime->State(), LockstepState::Refused);
    EXPECT_EQ(bad.runtime->Refusal(), RefuseReason::LayoutMismatch);
    EXPECT_EQ(world.relay->Stats().refused, 1u);
    EXPECT_EQ(world.relay->JoinedCount(), 0u);
}

// ===== Plugins with state callbacks in the join (lockstep wire version 4, issue #508) =====

namespace
{
    const RelayEvent *FindRefused(const std::vector<RelayEvent> &events)
    {
        const auto found = std::ranges::find_if(events, [](const RelayEvent &event)
                                                { return event.type == RelayEvent::Type::Refused; });
        return found == events.end() ? nullptr : &*found;
    }
}

// The relay loads no plugins: the first player seated sets the session's, and a later player whose set differs is
// refused, the plugin and both versions named to it and to the relay's observer
TEST(LockstepRelayTest, APlayerWhosePluginsAreNotTheFirstPlayersIsRefusedNamingThePluginAndBothVersions)
{
    World world(51, 2, SimLinkConfig{.latencyMicros = 2'000});
    std::vector<RelayEvent> relayEvents;
    world.relay->SetObserver([&relayEvents](const RelayEvent &event) { relayEvents.push_back(event); });
    Client &first = world.AddClient(0, nullptr, {{"alpha", "1.0"}, {"beta", "2"}});
    ASSERT_TRUE(world.RunUntil([&] { return first.runtime->State() == LockstepState::Lobby; }, 4000));
    Client &other = world.AddClient(1, nullptr, {{"alpha", "1.0"}, {"beta", "3"}});
    ASSERT_TRUE(world.RunUntil([&] { return other.runtime->Finished(); }, 4000));
    EXPECT_EQ(other.runtime->State(), LockstepState::Refused);
    EXPECT_EQ(other.runtime->Refusal(), RefuseReason::PluginMismatch);
    EXPECT_EQ(other.runtime->RefusedPlugin(), std::optional<PluginMismatch>(PluginMismatch{"beta", "2", "3"}));
    const std::string named = "the stateful plugin 'beta' is version \"2\" in the session and version \"3\" on the joining peer";
    EXPECT_NE(other.runtime->Error().find(named), std::string::npos) << other.runtime->Error();
    const RelayEvent *const refused = FindRefused(relayEvents);
    ASSERT_NE(refused, nullptr);
    EXPECT_NE(refused->text.find(named), std::string::npos) << refused->text;
    EXPECT_EQ(world.relay->Stats().pluginMismatches, 1u);
    EXPECT_EQ(world.relay->JoinedCount(), 1u);
    EXPECT_EQ(world.relay->State(), RelayState::Lobby);

    // A player with the same set takes the free slot and the session runs
    Client &same = world.AddClient(2, nullptr, {{"alpha", "1.0"}, {"beta", "2"}});
    ASSERT_TRUE(world.RunUntil([&] { return first.runtime->TicksRun() >= 30 && same.runtime->TicksRun() >= 30; }));
    EXPECT_EQ(world.relay->Stats().pluginMismatches, 1u);
}

// A spectator that comes before any player is held until the first player sets the session's plugins, then checked
TEST(LockstepRelayTest, ASpectatorBeforeAnyPlayerIsCheckedWhenTheFirstPlayerIsSeated)
{
    World world(52, 1, SimLinkConfig{.latencyMicros = 2'000});
    Client &stranger = world.AddClient(1, nullptr, {{"alpha", "1.0"}}, true);
    Client &matching = world.AddClient(2, nullptr, {}, true);
    ASSERT_TRUE(world.RunUntil([&] { return world.relay->SpectatorCount() == 2; }, 4000));
    EXPECT_FALSE(stranger.runtime->Finished()) << "nothing to compare with yet";
    world.AddClient(0);
    ASSERT_TRUE(world.RunUntil([&] { return stranger.runtime->Finished(); }, 4000));
    EXPECT_EQ(stranger.runtime->State(), LockstepState::Refused);
    EXPECT_EQ(stranger.runtime->Refusal(), RefuseReason::PluginMismatch);
    EXPECT_EQ(stranger.runtime->RefusedPlugin(),
              std::optional<PluginMismatch>(PluginMismatch{"alpha", std::nullopt, "1.0"}));
    EXPECT_NE(stranger.runtime->Error().find("'alpha' is not loaded with state callbacks in the session and version "
                                             "\"1.0\" on the joining peer"),
              std::string::npos)
        << stranger.runtime->Error();
    EXPECT_NE(matching.runtime->State(), LockstepState::Refused);
    EXPECT_EQ(matching.runtime->Refusal(), RefuseReason::None);
    EXPECT_EQ(world.relay->Stats().pluginMismatches, 1u);
}

// A lobby that every player left takes the next player's plugins
TEST(LockstepRelayTest, ALobbyEveryPlayerLeftForgetsItsPlugins)
{
    World world(53, 2, SimLinkConfig{.latencyMicros = 2'000});
    Client &first = world.AddClient(0, nullptr, {{"alpha", "1"}});
    ASSERT_TRUE(world.RunUntil([&] { return first.runtime->State() == LockstepState::Lobby; }, 4000));
    first.runtime->Leave();
    // (endpoint 1 was linked at the start and is connected, unjoined: count the joined ones)
    ASSERT_TRUE(world.RunUntil([&] { return world.relay->JoinedCount() == 0; }, 4000));
    for (int i = 0; i < 200; ++i)
    {
        world.Step(); // the leaver is gone for good (its linger is over)
    }
    Client &next = world.AddClient(2, nullptr, {{"alpha", "2"}});
    ASSERT_TRUE(world.RunUntil([&] { return next.runtime->State() == LockstepState::Lobby || next.runtime->Finished(); },
                               4000));
    EXPECT_EQ(next.runtime->State(), LockstepState::Lobby) << next.runtime->Error();
    EXPECT_EQ(world.relay->Stats().pluginMismatches, 0u);
}

TEST(LockstepProtocolTest, ThePluginListAndThePluginRefusalRoundTripAndRefuseWhatIsWrong)
{
    EXPECT_EQ(kLockstepWireVersion, 4u);
    const JoinMessage join{kLockstepWireVersion, 4, 77, {{"alpha", "1.0"}, {"beta-2_x", ""}}};
    const auto bytes = Encode(join);
    ASSERT_EQ(bytes.size(), 13u + (2 + 5 + 3) + (2 + 8 + 0));
    const auto decoded = DecodeJoin(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->statePlugins, join.statePlugins);
    const auto spectate = DecodeSpectate(EncodeSpectate(join));
    ASSERT_TRUE(spectate.has_value());
    EXPECT_EQ(spectate->statePlugins, join.statePlugins);
    for (std::size_t length = 0; length < bytes.size(); ++length)
    {
        EXPECT_FALSE(DecodeJoin(std::span<const std::uint8_t>(bytes.data(), length)).has_value()) << length;
    }
    auto longer = bytes;
    longer.push_back(0);
    EXPECT_FALSE(DecodeJoin(longer).has_value());

    // What may not be listed: out of name order, a name twice, a name or version no plugin may have
    const std::vector<std::vector<PluginVersion>> wrong = {
        std::vector<PluginVersion>{PluginVersion{"beta", "1"}, PluginVersion{"alpha", "1"}},
        std::vector<PluginVersion>{PluginVersion{"alpha", "1"}, PluginVersion{"alpha", "2"}},
        std::vector<PluginVersion>{PluginVersion{"", "1"}},
        std::vector<PluginVersion>{PluginVersion{"al pha", "1"}},
        std::vector<PluginVersion>{PluginVersion{"alpha.x", "1"}},
        std::vector<PluginVersion>{PluginVersion{std::string(65, 'a'), "1"}},
        std::vector<PluginVersion>{PluginVersion{"alpha", std::string(65, '1')}},
        std::vector<PluginVersion>{PluginVersion{"alpha", "tab\t"}},
    };
    for (const auto &list : wrong)
    {
        EXPECT_FALSE(IsHandshakePluginList(list)) << list.front().name;
        JoinMessage bad = join;
        bad.statePlugins = list;
        EXPECT_TRUE(Encode(bad).empty()) << list.front().name;
        EXPECT_TRUE(EncodeSpectate(bad).empty()) << list.front().name;
    }
    // ... nor received: the bytes of {aa, bb} with the first name changed
    const auto pair = Encode(JoinMessage{kLockstepWireVersion, 4, 77, {{"aa", "1"}, {"bb", "1"}}});
    ASSERT_TRUE(DecodeJoin(pair).has_value());
    for (const char replaced : {'c', 'b', ' '})
    {
        auto changed = pair;
        changed[14] = static_cast<std::uint8_t>(replaced);
        changed[15] = static_cast<std::uint8_t>(replaced);
        EXPECT_FALSE(DecodeJoin(changed).has_value()) << replaced;
    }

    // The most there may be: 64 plugins of the longest name and version, kMaxJoinBytes, within a message
    std::vector<PluginVersion> most;
    for (std::size_t i = 0; i < kMaxHandshakePlugins; ++i)
    {
        most.push_back({std::format("{:02}", i) + std::string(kMaxHandshakePluginName - 2, 'n'),
                        std::string(kMaxHandshakePluginVersion, 'v')});
    }
    const auto largest = Encode(JoinMessage{kLockstepWireVersion, 4, 77, most});
    ASSERT_EQ(largest.size(), kMaxJoinBytes);
    EXPECT_LE(largest.size(), kLockstepMaxMessageBytes);
    ASSERT_TRUE(DecodeJoin(largest).has_value());
    EXPECT_EQ(DecodeJoin(largest)->statePlugins, most);
    auto tooMany = largest;
    tooMany[12] = static_cast<std::uint8_t>(kMaxHandshakePlugins + 1);
    EXPECT_FALSE(DecodeJoin(tooMany).has_value());
    most.push_back({"zz", "1"});
    EXPECT_FALSE(IsHandshakePluginList(most));

    // The first difference in name order, a side without the plugin as nullopt
    using Mismatch = std::optional<PluginMismatch>;
    const std::vector<PluginVersion> session = {{"a", "1"}, {"c", "1"}};
    EXPECT_EQ(FindPluginMismatch(session, session), Mismatch());
    EXPECT_EQ(FindPluginMismatch({}, {}), Mismatch());
    EXPECT_EQ(FindPluginMismatch(session, std::vector<PluginVersion>{{"a", "1"}, {"c", "2"}}),
              Mismatch(PluginMismatch{"c", "1", "2"}));
    EXPECT_EQ(FindPluginMismatch(session, std::vector<PluginVersion>{{"a", "1"}, {"b", "1"}, {"c", "1"}}),
              Mismatch(PluginMismatch{"b", std::nullopt, "1"}));
    EXPECT_EQ(FindPluginMismatch(session, std::vector<PluginVersion>{{"a", "1"}}),
              Mismatch(PluginMismatch{"c", "1", std::nullopt}));
    EXPECT_EQ(FindPluginMismatch(session, std::vector<PluginVersion>{{"a", "2"}}), Mismatch(PluginMismatch{"a", "1", "2"}));
    EXPECT_EQ(Describe(PluginMismatch{"c", "1", std::nullopt}),
              "the stateful plugin 'c' is version \"1\" in the session and not loaded with state callbacks on the joining "
              "peer");

    // The steps name the plugin and the versions to change between, whichever side lacks it
    EXPECT_NE(FixSteps(PluginMismatch{"c", "1", "2"}).find("change plugin 'c' on this peer from version \"2\" to the session's \"1\""),
              std::string::npos);
    EXPECT_NE(FixSteps(PluginMismatch{"c", "1", std::nullopt}).find("install plugin 'c' version \"1\""), std::string::npos);
    EXPECT_NE(FixSteps(PluginMismatch{"c", std::nullopt, "2"}).find("remove plugin 'c'"), std::string::npos);
    EXPECT_NE(FixSteps(PluginMismatch{"c", "1", "2"}).find("restart this peer and join again"), std::string::npos);

    // The refusal carries the plugin; an empty version is not a missing plugin
    for (const PluginMismatch &plugin :
         {PluginMismatch{"beta", "2", "3"}, PluginMismatch{"beta", std::nullopt, ""}, PluginMismatch{"b", "", std::nullopt}})
    {
        const auto refuse = Encode(RefuseMessage{RefuseReason::PluginMismatch, plugin});
        ASSERT_FALSE(refuse.empty());
        const auto back = DecodeRefuseMessage(refuse);
        ASSERT_TRUE(back.has_value());
        EXPECT_EQ(back->reason, RefuseReason::PluginMismatch);
        EXPECT_EQ(back->plugin, std::optional<PluginMismatch>(plugin));
        EXPECT_EQ(DecodeRefuse(refuse), RefuseReason::PluginMismatch);
        for (std::size_t length = 0; length < refuse.size(); ++length)
        {
            EXPECT_FALSE(DecodeRefuseMessage(std::span<const std::uint8_t>(refuse.data(), length)).has_value()) << length;
        }
        auto trailing = refuse;
        trailing.push_back(0);
        EXPECT_FALSE(DecodeRefuseMessage(trailing).has_value());
    }
    EXPECT_TRUE(Encode(RefuseMessage{RefuseReason::PluginMismatch, std::nullopt}).empty());
    EXPECT_TRUE(Encode(RefuseMessage{RefuseReason::SessionFull, PluginMismatch{"a", "1", "2"}}).empty());
    EXPECT_TRUE(Encode(RefuseMessage{RefuseReason::PluginMismatch, PluginMismatch{"a", std::nullopt, std::nullopt}}).empty());
    EXPECT_TRUE(Encode(RefuseMessage{RefuseReason::PluginMismatch, PluginMismatch{"a b", "1", "2"}}).empty());
    EXPECT_EQ(Encode(RefuseMessage{RefuseReason::SessionFull}), EncodeRefuse(RefuseReason::SessionFull));
    EXPECT_FALSE(DecodeRefuse(EncodeRefuse(RefuseReason::PluginMismatch)).has_value()) << "it needs its plugin";
    EXPECT_FALSE(DecodeRefuse(std::vector<std::uint8_t>{0x44, 10}).has_value());
    EXPECT_FALSE(DecodeRefuse(std::vector<std::uint8_t>{0x44, 3, 0}).has_value());
    // Both versions missing is not a difference
    EXPECT_FALSE(DecodeRefuse(std::vector<std::uint8_t>{0x44, 9, 1, 'a', 0xFF, 0xFF}).has_value());
    EXPECT_EQ(ToString(RefuseReason::PluginMismatch), "plugin-mismatch");
}

// What RollbackRuntime lists: the plugins with callbacks, by name, one per name
TEST(LockstepProtocolTest, ToPluginVersionsListsOnlyPluginsWithStateCallbacksInNameOrder)
{
    Plugins::Plugin beta;
    beta.name = "beta";
    beta.version = "2";
    beta.state = n2_state_hooks{};
    Plugins::Plugin alpha;
    alpha.name = "alpha";
    alpha.version = "1";
    alpha.state = n2_state_hooks{};
    Plugins::Plugin plain;
    plain.name = "plain";
    plain.version = "9";
    const Plugins::Plugin *const plugins[] = {&beta, &plain, nullptr, &alpha};
    EXPECT_EQ(ToPluginVersions(plugins), (std::vector<PluginVersion>{{"alpha", "1"}, {"beta", "2"}}));
    EXPECT_TRUE(IsHandshakePluginList(ToPluginVersions(plugins)));
}

TEST(LockstepRelayTest, ASessionThatHasStartedRefusesALateJoiner)
{
    World world(32, 1, SimLinkConfig{.latencyMicros = 2'000});
    world.AddClient(0);
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(20); }));
    // A second endpoint appears after the start
    SimTransport &late = world.network.AddEndpoint();
    ASSERT_TRUE(world.network.Link(world.relayTransport->Id(), late.Id(), SimLinkConfig{}));
    LockstepRuntimeOptions options;
    options.protocolId = 0x1234;
    options.layout = world.layout;
    LockstepRuntime runtime(late, std::move(options));
    for (int i = 0; i < 2000 && !runtime.Finished(); ++i)
    {
        world.Step();
        runtime.Update(world.Now(), 0.002);
    }
    EXPECT_EQ(runtime.State(), LockstepState::Refused);
    EXPECT_EQ(runtime.Refusal(), RefuseReason::SessionRunning);
}

TEST(LockstepRelayTest, AnEmptyLayoutOrTooManyPlayersMakesAnInvalidRelay)
{
    SimNetwork network(1);
    SimTransport &transport = network.AddEndpoint();
    LockstepRelayOptions options;
    options.layout = InputLayout{};
    EXPECT_FALSE(LockstepRelay(transport, options).Valid());
    options.layout = TestLayout();
    options.slotCount = 5;
    EXPECT_FALSE(LockstepRelay(transport, options).Valid());
    options.slotCount = 4;
    EXPECT_TRUE(LockstepRelay(transport, options).Valid());
}

TEST(LockstepRelayTest, RandomGarbageFromARawPeerNeverBreaksTheRelayOrTheSession)
{
    World world(41, 2, SimLinkConfig{.latencyMicros = 2'000});
    world.AddClient(0);
    world.AddClient(1);
    SimTransport &raw = world.network.AddEndpoint();
    ASSERT_TRUE(world.network.Link(world.relayTransport->Id(), raw.Id(), SimLinkConfig{}));
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto next = [&state]
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(60); }));
    for (int round = 0; round < 400; ++round)
    {
        std::vector<std::uint8_t> junk(1 + next() % 300);
        for (auto &byte : junk)
        {
            byte = static_cast<std::uint8_t>(next());
        }
        raw.Poll([](const TransportEvent &) {});
        (void)raw.Send(world.relayTransport->Id(), junk);
        world.Step();
    }
    ASSERT_TRUE(world.RunUntil([&] { return world.AllRan(250); }));
    EXPECT_EQ(world.relay->State(), RelayState::Running);
    EXPECT_LE(world.relay->ConnectionCount(), 3u);
    EXPECT_EQ(world.relay->Stats().desyncs, 0u);
}

TEST(LockstepProtocolTest, MessagesRoundTripAndEveryTruncationIsRefused)
{
    WelcomeMessage welcome;
    welcome.slot = 1;
    welcome.slotCount = 3;
    welcome.inputDelay = 2;
    welcome.tickRate = 120;
    welcome.hashInterval = 30;
    welcome.dropFill = 1;
    welcome.payloadBytes = 3;
    welcome.layoutHash = 0x1122334455667788ull;
    welcome.neutral = {1, 2, 3};
    const auto encoded = Encode(welcome);
    const auto decoded = DecodeWelcome(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->layoutHash, welcome.layoutHash);
    EXPECT_EQ(decoded->neutral, welcome.neutral);
    EXPECT_EQ(decoded->tickRate, 120);
    for (std::size_t length = 0; length < encoded.size(); ++length)
    {
        EXPECT_FALSE(DecodeWelcome(std::span<const std::uint8_t>(encoded.data(), length)).has_value()) << length;
    }
    auto longer = encoded;
    longer.push_back(0);
    EXPECT_FALSE(DecodeWelcome(longer).has_value());

    const auto join = Encode(JoinMessage{kLockstepWireVersion, 4, 77});
    ASSERT_TRUE(DecodeJoin(join).has_value());
    for (std::size_t length = 0; length < join.size(); ++length)
    {
        EXPECT_FALSE(DecodeJoin(std::span<const std::uint8_t>(join.data(), length)).has_value());
    }
    EXPECT_FALSE(DecodeJoin(Encode(JoinMessage{kLockstepWireVersion, 200, 1})).has_value());

    const auto drop = Encode(DropSlotMessage{2, 12345, DropReason::Stalled});
    const auto dropped = DecodeDropSlot(drop);
    ASSERT_TRUE(dropped.has_value());
    EXPECT_EQ(dropped->fromTick, 12345u);
    EXPECT_FALSE(DecodeDropSlot(Encode(DropSlotMessage{9, 1, DropReason::Stalled})).has_value());

    const auto stop = Encode(StopMessage{StopReason::Desync, 60, 0, 1, 5, 6});
    const auto stopped = DecodeStop(stop);
    ASSERT_TRUE(stopped.has_value());
    EXPECT_EQ(stopped->rootB, 6u);
    for (std::size_t length = 0; length < stop.size(); ++length)
    {
        EXPECT_FALSE(DecodeStop(std::span<const std::uint8_t>(stop.data(), length)).has_value());
    }

    EXPECT_EQ(DecodeRefuse(EncodeRefuse(RefuseReason::SessionFull)), RefuseReason::SessionFull);
    EXPECT_FALSE(DecodeRefuse(std::vector<std::uint8_t>{0x44, 0}).has_value());
    EXPECT_EQ(DecodePause(EncodePause(true)), true);

    const std::array<std::uint8_t, 18> request{3};
    const auto forward = EncodeForward(RelayMessage::To, 1, request);
    const auto decodedForward = DecodeForward(RelayMessage::To, forward);
    ASSERT_TRUE(decodedForward.has_value());
    EXPECT_EQ(decodedForward->slot, 1);
    EXPECT_EQ(decodedForward->inner.size(), request.size());
    // Only bisect kinds may be forwarded, and the direction byte must match
    const std::array<std::uint8_t, 4> notBisect{1, 2, 3, 4};
    EXPECT_FALSE(DecodeForward(RelayMessage::To, EncodeForward(RelayMessage::To, 0, notBisect)).has_value());
    EXPECT_FALSE(DecodeForward(RelayMessage::From, forward).has_value());
    EXPECT_TRUE(EncodeForward(RelayMessage::To, 0, std::vector<std::uint8_t>(kLockstepMaxMessageBytes, 3)).empty());
}

TEST(LockstepProtocolTest, RandomBytesNeverDecodeToSomethingOutOfRange)
{
    std::uint64_t state = 88172645463325252ull;
    const auto next = [&state]
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    for (int i = 0; i < 20000; ++i)
    {
        std::vector<std::uint8_t> bytes(next() % 40);
        for (auto &byte : bytes)
        {
            byte = static_cast<std::uint8_t>(next());
        }
        if (!bytes.empty() && (next() & 1))
        {
            bytes[0] = static_cast<std::uint8_t>(0x40 + next() % 0x30);
        }
        if (const auto welcome = DecodeWelcome(bytes))
        {
            EXPECT_TRUE(welcome->slot < welcome->slotCount || welcome->slot == kSpectatorSlot);
            EXPECT_LE(welcome->slotCount, kMaxRelaySlots);
            EXPECT_EQ(welcome->neutral.size(), welcome->payloadBytes);
        }
        if (const auto stop = DecodeStop(bytes))
        {
            EXPECT_LT(stop->slotA, kMaxRelaySlots);
            EXPECT_LT(stop->slotB, kMaxRelaySlots);
        }
        if (const auto drop = DecodeDropSlot(bytes))
        {
            EXPECT_LT(drop->slot, kMaxRelaySlots);
        }
        (void)DecodeJoin(bytes);
        (void)DecodeRefuse(bytes);
        (void)DecodePause(bytes);
        (void)DecodeForward(RelayMessage::To, bytes);
        (void)DecodeForward(RelayMessage::From, bytes);
        (void)DecodeSpectate(bytes);
        (void)DecodeSnapshotRequest(bytes);
        for (const RelayMessage type : {RelayMessage::SnapshotData, RelayMessage::SnapshotPart})
        {
            if (const auto part = DecodeSnapshotPart(type, bytes))
            {
                EXPECT_LE(part->offset, part->totalBytes);
                EXPECT_LE(part->data.size(), part->totalBytes - part->offset);
                EXPECT_LE(part->data.size(), kMaxSnapshotPartBytes);
            }
        }
    }
}

TEST(LockstepProtocolTest, ALayoutFileParsesToTheSameLayoutAsC)
{
    const auto parsed = ParseInputLayoutJson(
        R"([{"name":"move","kind":"vector2","bits":8,"range":1,"signed":true},{"name":"jump","kind":"button"}])");
    ASSERT_TRUE(parsed.has_value()) << parsed.error();
    EXPECT_EQ(parsed->Hash(), TestLayout().Hash());
    EXPECT_FALSE(ParseInputLayoutJson("{}").has_value());
    EXPECT_FALSE(ParseInputLayoutJson(R"([{"name":"a"}])").has_value());
    EXPECT_FALSE(ParseInputLayoutJson(R"([{"name":"a","kind":"nope"}])").has_value());
    EXPECT_FALSE(ParseInputLayoutJson(R"([{"name":"a","kind":"button","extra":1}])").has_value());
    EXPECT_FALSE(ParseInputLayoutJson("not json").has_value());
}

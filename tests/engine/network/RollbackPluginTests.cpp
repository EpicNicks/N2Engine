#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

#include "RollbackPluginSupport.hpp"
#include "engine/Logger.hpp"
#include "engine/network/LockstepInputMapping.hpp"
#include "engine/network/LockstepRuntime.hpp"
#include "engine/network/RollbackSession.hpp"
#include "engine/network/n2net/SimTransport.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"
#include "engine/plugins/ProjectPlugins.hpp"

// Native plugins' simulation state under rollback (issue #480; docs/netcode.html#plugin-state): the snapshot holds what
// the plugin saves (format 4), the state hash what it hashes, a late joiner takes both, a joiner whose plugins differ is
// refused, a failing callback is reported, and a plugin without callbacks is warned about. The sessions over the relay are
// in RollbackRuntimeTests.cpp (RollbackRuntimePluginTest).

using namespace N2Engine;
using namespace N2Engine::Network;
using namespace N2Engine::Network::Testing;
using namespace N2Engine::Network::Testing::Rollback;
using Plugins::Plugin;
using Plugins::PluginRegistry;
using Plugins::Testing::ForgetOnExit;
using Plugins::Testing::StatefulPeer;

namespace
{
    constexpr std::uint32_t kDelay = 2;

    N2Net::TickInputs InputsFor(const InputLayout &layout, const std::uint32_t tick)
    {
        N2Net::TickInputs inputs;
        inputs.tick = tick;
        for (std::uint32_t slot = 0; slot < 2; ++slot)
        {
            inputs.inputs[slot] = tick < kDelay ? N2Net::LockstepInput::FromBytes(layout.NeutralPayload()).value()
                                                : ScriptedInput(layout, slot, tick);
        }
        return inputs;
    }

    /// A two-slot Arena with its own copy of the stateful plugin
    struct Game
    {
        explicit Game(const InputLayout &layout) : arena(2, layout)
        {
            arena.events = &events;
            GiveStatefulPlugin(arena, plugin);
        }

        [[nodiscard]] bool Run(const std::uint32_t from, const std::uint32_t to)
        {
            for (std::uint32_t tick = from; tick < to; ++tick)
            {
                if (!StepWithPlugin(arena, plugin, InputsFor(arena.layout, tick)))
                {
                    return false;
                }
            }
            return true;
        }

        StatefulPeer plugin;
        Arena arena;
        RollbackEventQueue events;
    };

    N2Net::HashTree TreeOf(Arena &arena, const std::uint32_t tick = 0)
    {
        auto tree = BuildStateHashTree(arena.world, arena.rollback.Layouts(), tick, nullptr, arena.rollback.StatePlugins());
        EXPECT_TRUE(tree.has_value());
        return tree.value_or(N2Net::HashTree());
    }

    struct LogLines
    {
        LogLines()
        {
            id = Logger::logEvent += [this](const std::string_view message, Logger::LogLevel)
            { lines.emplace_back(message); };
        }
        ~LogLines() { Logger::logEvent -= id; }
        LogLines(const LogLines &) = delete;
        LogLines &operator=(const LogLines &) = delete;

        [[nodiscard]] std::size_t Count(const std::string_view part) const
        {
            std::size_t count = 0;
            for (const std::string &line : lines)
            {
                count += line.find(part) != std::string::npos ? 1 : 0;
            }
            return count;
        }

        std::vector<std::string> lines;
        std::size_t id = 0;
    };

    bool Contains(const std::string &text, const std::string_view part) { return text.find(part) != std::string::npos; }

    /// Rewrites the trailing checksum (FNV-1a 64) after a test changed the bytes
    void Reseal(std::vector<std::uint8_t> &bytes)
    {
        std::uint64_t hash = 14695981039346656037ull;
        for (std::size_t i = 0; i + 8 < bytes.size(); ++i)
        {
            hash = (hash ^ bytes[i]) * 1099511628211ull;
        }
        for (std::size_t i = 0; i < 8; ++i)
        {
            bytes[bytes.size() - 8 + i] = static_cast<std::uint8_t>((hash >> (8 * i)) & 0xFFu);
        }
    }

    std::string DecodeErrorOf(const std::vector<WorldSnapshot::PluginState> &plugins)
    {
        WorldSnapshot snapshot;
        snapshot.plugins = plugins;
        const auto decoded = DeserializeWorldSnapshot(SerializeWorldSnapshot(snapshot));
        return decoded.has_value() ? std::string("(decoded)") : decoded.error();
    }

    WorldSnapshot::PluginState Entry(std::string name, const std::size_t bytes = 1, std::string version = "1")
    {
        return {std::move(name), std::move(version), std::vector<std::byte>(bytes, std::byte{7})};
    }

    int StatelessEntry(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "rollback-stateless";
        return 0;
    }
}

TEST(RollbackPluginTest, ARestorePutsThePluginsStateBackAndTheRunRepeats)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 20));
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(20, snapshot)) << game.arena.rollback.LastError();
    ASSERT_EQ(snapshot.plugins.size(), 1u);
    EXPECT_EQ(snapshot.plugins[0].name, "n2stateful");
    EXPECT_EQ(snapshot.plugins[0].version, "1.0");
    EXPECT_EQ(snapshot.plugins[0].bytes.size(), N2_STATEFUL_BYTES);
    const std::int64_t total = game.plugin.instance.total;
    const std::uint64_t root = TreeOf(game.arena, 20).Root();

    ASSERT_TRUE(game.Run(20, 45));
    const std::int64_t later = game.plugin.instance.total;
    const std::string dump = game.arena.Dump();
    EXPECT_NE(later, total);

    const auto restored = game.arena.rollback.Restore(snapshot);
    ASSERT_TRUE(restored.has_value()) << restored.error();
    EXPECT_EQ(game.plugin.instance.total, total);
    EXPECT_EQ(game.plugin.instance.steps, 20u);
    EXPECT_EQ(TreeOf(game.arena, 20).Root(), root);
    ASSERT_TRUE(game.Run(20, 45));
    EXPECT_EQ(game.plugin.instance.total, later);
    EXPECT_EQ(game.arena.Dump(), dump);
}

TEST(RollbackPluginTest, TheStateHashCoversThePluginAndAWorldWithoutOneIsAsBefore)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    const N2Net::HashTree before = TreeOf(game.arena);
    ASSERT_FALSE(before.Objects().empty());
    ASSERT_EQ(before.Objects()[0].id, kPhysicsObjectId);
    ASSERT_EQ(before.Objects()[0].fields.size(), 1u) << "no physics here, the plugin's leaf alone";
    EXPECT_EQ(before.Objects()[0].fields[0].fieldId, kPluginFieldId);
    EXPECT_EQ(DescribeHashedField(game.arena.world, game.arena.rollback.Layouts(), kPhysicsObjectId, kPluginFieldId,
                                  game.arena.rollback.StatePlugins()),
              "<plugin n2stateful>");

    game.plugin.instance.steps += 1; // only the plugin's own state
    EXPECT_NE(TreeOf(game.arena).Root(), before.Root());
    game.plugin.instance.steps -= 1;
    EXPECT_EQ(TreeOf(game.arena).Root(), before.Root());
    game.plugin.plugin.version = "2.0"; // the same state under another version
    EXPECT_NE(TreeOf(game.arena).Root(), before.Root());
    game.plugin.plugin.version = "1.0";

    Arena plain(2, layout);
    plain.rollback.SetStatePlugins({});
    const N2Net::HashTree without = TreeOf(plain);
    ASSERT_EQ(without.Objects().size(), 2u) << "the two avatars and no object 0";
    EXPECT_EQ(without.Objects()[0].id, 1u);
    WorldSnapshot snapshot;
    ASSERT_TRUE(plain.rollback.Save(0, snapshot));
    EXPECT_TRUE(snapshot.plugins.empty());
}

// The forms that take a list keep only the plugins with callbacks, in name order, at most MaxStatePlugins of them: a
// caller passing PluginRegistry::Loaded() (load order, stateless ones too) gets the tree every peer gets
TEST(RollbackPluginTest, TheHashNormalisesThePluginListItIsGiven)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    Plugin first = game.plugin.plugin;
    first.name = "a-plugin";
    Plugin second = game.plugin.plugin;
    second.name = "b-plugin";
    Plugin stateless;
    stateless.name = "0-stateless";
    const std::vector<const Plugin *> sorted = {&first, &second};
    const std::vector<const Plugin *> given = {&second, &stateless, &first};
    const auto build = [&](const std::vector<const Plugin *> &plugins)
    {
        auto tree = BuildStateHashTree(game.arena.world, game.arena.rollback.Layouts(), 0, nullptr, plugins);
        EXPECT_TRUE(tree.has_value());
        return tree.value_or(N2Net::HashTree());
    };
    EXPECT_EQ(build(given).Root(), build(sorted).Root());
    const auto describe = [&](const std::size_t place)
    {
        return DescribeHashedField(game.arena.world, game.arena.rollback.Layouts(), kPhysicsObjectId,
                                   static_cast<std::uint16_t>(kPluginFieldId + place), given);
    };
    EXPECT_EQ(describe(0), "<plugin a-plugin>");
    EXPECT_EQ(describe(1), "<plugin b-plugin>");
    EXPECT_EQ(describe(2), "");

    // More than there may be: the leaves stop at MaxStatePlugins and never reach the physics leaves' ids
    std::vector<Plugin> many(300, game.plugin.plugin);
    std::vector<const Plugin *> manyPointers;
    for (std::size_t i = 0; i < many.size(); ++i)
    {
        many[i].name = std::format("p-{:03}", i);
        manyPointers.push_back(&many[i]);
    }
    const N2Net::HashTree tree = build(manyPointers);
    ASSERT_FALSE(tree.Objects().empty());
    ASSERT_EQ(tree.Objects()[0].id, kPhysicsObjectId);
    EXPECT_EQ(tree.Objects()[0].fields.size(), PluginRegistry::MaxStatePlugins);
    for (const auto &field : tree.Objects()[0].fields)
    {
        EXPECT_GE(field.fieldId, kPluginFieldId);
        EXPECT_LT(static_cast<std::size_t>(field.fieldId), kPluginFieldId + PluginRegistry::MaxStatePlugins);
    }
}

TEST(RollbackPluginTest, ASessionThatGuessedWrongEndsWithThePluginStateOfLockstep)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    constexpr std::uint32_t kTicks = 40;
    Game reference(layout);
    for (std::uint32_t tick = 0; tick < kTicks; ++tick)
    {
        ASSERT_TRUE(StepWithPlugin(reference.arena, reference.plugin, InputsFor(layout, tick)));
        (void)reference.arena.rollback.ReleaseConfirmed(tick + 1);
    }

    Game game(layout);
    RollbackConfig config;
    config.slotCount = 2;
    config.localSlot = 0;
    config.inputDelay = kDelay;
    config.rollbackWindow = 8;
    config.layout = *MakeLockstepLayoutInfo(layout);
    RollbackHost host;
    host.save = [&game](const std::uint32_t tick, WorldSnapshot &out) { return game.arena.rollback.Save(tick, out); };
    host.restore = [&game](const WorldSnapshot &snapshot) { return game.arena.rollback.Restore(snapshot); };
    host.step = [&game](const N2Net::TickInputs &inputs) { return StepWithPlugin(game.arena, game.plugin, inputs); };
    host.confirmed = [&game](const std::uint32_t first) { (void)game.arena.rollback.ReleaseConfirmed(first); };
    host.resimulated = [&game] { (void)game.arena.rollback.ReleasePool(); };
    RollbackSession session(config, std::move(host));
    game.arena.events = &session.Events();

    for (std::uint32_t tick = kDelay; tick < kTicks; ++tick)
    {
        std::uint32_t assigned = 0;
        ASSERT_EQ(session.SubmitLocal(ScriptedInput(layout, 0, tick), assigned), N2Net::SubmitResult::Accepted);
    }
    const auto drain = [&session]
    {
        while (session.CurrentTick() < kTicks && session.Advance().result == AdvanceResult::Ran)
        {
        }
    };
    drain();
    // The remote inputs arrive five ticks late
    for (std::uint32_t tick = kDelay; tick < kTicks; ++tick)
    {
        ASSERT_EQ(session.SubmitRemote(1, tick, ScriptedInput(layout, 1, tick)), N2Net::SubmitResult::Accepted) << tick;
        drain();
    }
    drain();
    (void)session.Advance(); // performs a rollback the last input scheduled
    ASSERT_TRUE(session.Error().empty()) << session.Error();
    ASSERT_EQ(session.CurrentTick(), kTicks);
    ASSERT_EQ(session.ConfirmedTick(), kTicks);
    EXPECT_GT(session.Stats().rollbacks, 0u);
    EXPECT_EQ(game.plugin.instance.steps, kTicks) << "a resimulated tick is not counted twice";
    EXPECT_EQ(game.plugin.instance.total, reference.plugin.instance.total);
    EXPECT_EQ(game.arena.Dump(), reference.arena.Dump());
    EXPECT_EQ(TreeOf(game.arena, kTicks).Root(), TreeOf(reference.arena, kTicks).Root());
}

TEST(RollbackPluginTest, TheSerialisedSnapshotCarriesTheStateAndALateJoinerRunsOnInStep)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game first(layout);
    ASSERT_TRUE(first.Run(0, 47));
    WorldSnapshot snapshot;
    ASSERT_TRUE(first.arena.rollback.Save(47, snapshot));
    const std::vector<std::uint8_t> bytes = SerializeWorldSnapshot(snapshot);
    EXPECT_EQ(bytes[4], 4u) << "the format";
    const auto decoded = DeserializeWorldSnapshot(bytes);
    ASSERT_TRUE(decoded.has_value()) << decoded.error();
    EXPECT_EQ(decoded->plugins, snapshot.plugins);
    EXPECT_EQ(SerializeWorldSnapshot(*decoded), bytes) << "the form is canonical";

    Game joiner(layout);
    joiner.plugin.instance.total = 12345; // whatever it held is replaced
    const auto joined = joiner.arena.rollback.RestoreForJoin(*decoded);
    ASSERT_TRUE(joined.has_value()) << joined.error();
    EXPECT_EQ(joiner.plugin.instance.total, first.plugin.instance.total);
    EXPECT_EQ(joiner.plugin.instance.steps, 47u);
    for (std::uint32_t tick = 47; tick < 90; ++tick)
    {
        ASSERT_TRUE(first.Run(tick, tick + 1));
        ASSERT_TRUE(joiner.Run(tick, tick + 1));
        ASSERT_EQ(TreeOf(joiner.arena, tick + 1).Root(), TreeOf(first.arena, tick + 1).Root()) << "tick " << tick;
    }
    EXPECT_EQ(joiner.arena.Dump(), first.arena.Dump());
}

TEST(RollbackPluginTest, AJoinerWhosePluginsDifferIsRefusedBeforeAnythingChanges)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game first(layout);
    std::uint32_t at = 0;
    for (; at < 30 || (first.arena.world.Count() <= 2 && at < 400); ++at)
    {
        ASSERT_TRUE(first.Run(at, at + 1));
    }
    WorldSnapshot snapshot;
    ASSERT_TRUE(first.arena.rollback.Save(at, snapshot));
    ASSERT_GT(snapshot.objects.size(), 2u) << "some shots are alive, which a join would spawn";

    const auto expectRefused = [](Game &joiner, const WorldSnapshot &from, const std::string_view part)
    {
        const std::string before = joiner.arena.Dump();
        const std::int64_t total = joiner.plugin.instance.total;
        const auto joined = joiner.arena.rollback.RestoreForJoin(from);
        ASSERT_FALSE(joined.has_value());
        EXPECT_TRUE(Contains(joined.error(), part)) << joined.error();
        EXPECT_EQ(joiner.arena.world.Count(), 2u);
        EXPECT_EQ(joiner.arena.Dump(), before);
        EXPECT_EQ(joiner.plugin.instance.total, total);
        const auto restored = joiner.arena.rollback.Restore(from);
        ASSERT_FALSE(restored.has_value());
    };

    // The plugin is missing here (or has no state callbacks here)
    Game missing(layout);
    missing.arena.rollback.SetStatePlugins({});
    expectRefused(missing, snapshot, "this peer has no such plugin with state callbacks");

    // Another version
    Game other(layout);
    other.plugin.plugin.version = "2.0";
    expectRefused(other, snapshot, "native plugin 'n2stateful' is version '2.0' here and '1.0' in the snapshot");

    // The plugin is here and the peer that saved did not have it
    WorldSnapshot without = snapshot;
    without.plugins.clear();
    Game extra(layout);
    expectRefused(extra, without, "the snapshot holds no state for it");

    // The same entry twice, which no serialised snapshot can hold
    WorldSnapshot twice = snapshot;
    twice.plugins.push_back(twice.plugins[0]);
    Game doubled(layout);
    expectRefused(doubled, twice, "twice");
}

TEST(RollbackPluginTest, AnOlderSnapshotFormatIsRefused)
{
    std::vector<std::uint8_t> bytes = SerializeWorldSnapshot(WorldSnapshot{});
    ASSERT_TRUE(DeserializeWorldSnapshot(bytes).has_value());
    bytes[4] = 3;
    Reseal(bytes);
    const auto old = DeserializeWorldSnapshot(bytes);
    ASSERT_FALSE(old.has_value());
    EXPECT_EQ(old.error(), "world snapshot format 3 (this build reads 4)");
}

TEST(RollbackPluginTest, TheDecoderBoundsEveryPluginState)
{
    EXPECT_EQ(DecodeErrorOf({Entry("a", 0), Entry("b", Plugins::MaxStateBytes)}), "(decoded)");
    EXPECT_EQ(DecodeErrorOf({Entry("a", Plugins::MaxStateBytes), Entry("b", Plugins::MaxStateBytes)}), "(decoded)");
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("a", Plugins::MaxStateBytes + 1)}), "larger than a plugin's state may be"));
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("a", Plugins::MaxStateBytes), Entry("b", Plugins::MaxStateBytes),
                                        Entry("c", 1)}),
                         "larger than a plugin's state may be"))
        << "all of them together";
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("b"), Entry("a")}), "ascending order"));
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("a"), Entry("a")}), "ascending order"));
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("not a name")}), "ascending order"));
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("")}), "ascending order"));
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry(std::string(PluginRegistry::MaxNameLength + 1, 'a'))}), "name is too long"));
    EXPECT_TRUE(Contains(DecodeErrorOf({Entry("a", 1, std::string(PluginRegistry::MaxStateVersionLength + 1, 'v'))}),
                         "version is too long"));
    std::vector<WorldSnapshot::PluginState> many;
    for (std::size_t i = 0; i <= PluginRegistry::MaxStatePlugins; ++i)
    {
        many.push_back(Entry(std::format("p{:03}", i)));
    }
    EXPECT_TRUE(Contains(DecodeErrorOf(many), "more plugins than there may be"));
    many.pop_back();
    EXPECT_EQ(DecodeErrorOf(many), "(decoded)");

    // A length that reaches past the bytes there are: the state's size is the four bytes before its one byte
    WorldSnapshot one;
    one.plugins = {Entry("a")};
    std::vector<std::uint8_t> bytes = SerializeWorldSnapshot(one);
    bytes[bytes.size() - 8 - 1 - 4] = 200;
    Reseal(bytes);
    const auto cut = DeserializeWorldSnapshot(bytes);
    ASSERT_FALSE(cut.has_value());
    EXPECT_TRUE(Contains(cut.error(), "cut short in plugin state 0")) << cut.error();
}

TEST(RollbackPluginTest, AFailedSaveFailsTheSnapshotAndIsLoggedOnce)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    game.plugin.instance.fail_save = 1;
    const LogLines log;
    WorldSnapshot snapshot;
    EXPECT_FALSE(game.arena.rollback.Save(0, snapshot));
    EXPECT_FALSE(game.arena.rollback.Save(0, snapshot));
    EXPECT_EQ(game.arena.rollback.LastError(),
              "native plugin 'n2stateful': its save callback failed: asked to fail the save");
    EXPECT_EQ(log.Count("asked to fail the save"), 1u);
    EXPECT_EQ(game.arena.rollback.Stats().saves, 0u);
    game.plugin.instance.fail_save = 0;
    EXPECT_TRUE(game.arena.rollback.Save(0, snapshot));
}

TEST(RollbackPluginTest, AFailedLoadFailsTheRestoreAndTheJoin)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 10));
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(10, snapshot));
    game.plugin.instance.fail_load = 1;
    const auto restored = game.arena.rollback.Restore(snapshot);
    ASSERT_FALSE(restored.has_value());
    EXPECT_EQ(restored.error(), "native plugin 'n2stateful': its load callback failed: asked to fail the load");

    Game joiner(layout);
    joiner.plugin.instance.fail_load = 1;
    const auto joined = joiner.arena.rollback.RestoreForJoin(snapshot);
    ASSERT_FALSE(joined.has_value());
    EXPECT_TRUE(Contains(joined.error(), "asked to fail the load")) << joined.error();
}

TEST(RollbackPluginTest, AFailedHashStillGivesATreeWhichDiffersFromAWorkingPeers)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    const N2Net::HashTree good = TreeOf(game.arena);
    game.plugin.instance.fail_hash = 1;
    const LogLines log;
    const N2Net::HashTree bad = TreeOf(game.arena, 0);
    EXPECT_NE(bad.Root(), good.Root());
    ASSERT_FALSE(bad.Objects().empty());
    ASSERT_EQ(bad.Objects()[0].fields.size(), 1u);
    EXPECT_NE(bad.Objects()[0].fields[0].hash, good.Objects()[0].fields[0].hash);
    EXPECT_EQ(log.Count("asked to fail the hash"), 1u);

    // Logged once, not on every build (each checkpoint and each resimulation reaching it builds a tree)
    EXPECT_EQ(TreeOf(game.arena, 1).Root(), TreeOf(game.arena, 1).Root());
    EXPECT_EQ(log.Count("asked to fail the hash"), 1u);
    // A hash that worked ends it: the next failure is logged again
    game.plugin.instance.fail_hash = 0;
    EXPECT_EQ(TreeOf(game.arena).Root(), good.Root());
    game.plugin.instance.fail_hash = 1;
    (void)TreeOf(game.arena, 2);
    EXPECT_EQ(log.Count("asked to fail the hash"), 2u);
    game.plugin.instance.fail_hash = 0;
    (void)TreeOf(game.arena);
}

// A plugin linked into the program, loaded as a player loads a project's: every RollbackWorld made afterwards covers it
TEST(RollbackPluginTest, ALinkedInPluginOfTheProcessIsCoveredWithoutBeingAskedFor)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    PluginRegistry &registry = PluginRegistry::Instance();
    const ForgetOnExit forget{"n2stateful"};
    const Plugins::LinkedPlugin linked[] = {{"n2stateful", &n2_plugin_init_n2stateful}};
    const std::vector<std::string> names = {"n2stateful"};
    const auto report = Plugins::LoadProjectPlugins(names, {.linked = linked});
    ASSERT_EQ(report.loaded, names);
    {
        Arena arena(2, layout);
        const Plugin *const plugin = registry.Find("n2stateful");
        ASSERT_NE(plugin, nullptr);
        EXPECT_EQ(arena.rollback.StatePlugins(), std::vector<const Plugin *>{plugin});
        WorldSnapshot snapshot;
        ASSERT_TRUE(arena.rollback.Save(0, snapshot));
        ASSERT_EQ(snapshot.plugins.size(), 1u);
        EXPECT_EQ(snapshot.plugins[0].name, "n2stateful");
        const std::uint64_t root = arena.Root();
        ASSERT_TRUE(arena.rollback.Restore(snapshot).has_value());
        EXPECT_EQ(arena.Root(), root);
    }
    EXPECT_TRUE(registry.ForgetForTesting("n2stateful"));
    Arena after(2, layout);
    EXPECT_TRUE(after.rollback.StatePlugins().empty());
}

#ifdef N2_STATEFUL_PLUGIN_PATH

TEST(RollbackPluginTest, APluginLoadedFromALibraryIsSavedRestoredAndHashed)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    PluginRegistry &registry = PluginRegistry::Instance();
    const ForgetOnExit forget{"n2stateful_shared"};
    const auto loaded = registry.Load(std::filesystem::path(N2_STATEFUL_PLUGIN_PATH), "n2stateful_shared");
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    const Plugin &plugin = **loaded;
    Arena arena(2, layout);
    EXPECT_EQ(arena.rollback.StatePlugins(), std::vector<const Plugin *>{&plugin});

    const auto step = [&plugin](const std::int64_t amount)
    {
        n2_value argument{};
        argument.type = N2_TYPE_INT;
        argument.as.integer = amount;
        n2_value result{};
        std::array<char, N2_PLUGIN_ERROR_CAPACITY> error{};
        ASSERT_FALSE(plugin.functions.empty());
        ASSERT_EQ(plugin.functions[0].name, "step");
        ASSERT_EQ(plugin.functions[0].function(plugin.functions[0].user, &argument, 1, &result, error.data(),
                                               static_cast<std::uint32_t>(error.size())),
                  0)
            << error.data();
    };
    step(11);
    WorldSnapshot snapshot;
    ASSERT_TRUE(arena.rollback.Save(1, snapshot)) << arena.rollback.LastError();
    const std::uint64_t root = arena.Root(1);
    step(12);
    EXPECT_NE(arena.Root(1), root);
    const auto restored = arena.rollback.Restore(snapshot);
    EXPECT_TRUE(restored.has_value()) << restored.error();
    EXPECT_EQ(arena.Root(1), root);
}

#endif

TEST(RollbackPluginTest, ASessionNamesEveryLoadedPluginWithoutStateCallbacks)
{
    PluginRegistry &registry = PluginRegistry::Instance();
    const ForgetOnExit forget{"rollback-stateless", "n2stateful"};
    ASSERT_TRUE(registry.Register(&StatelessEntry).has_value());
    ASSERT_TRUE(registry.Register(&n2_plugin_init_n2stateful).has_value());
    {
        N2Net::SimNetwork network(1);
        N2Net::SimTransport &transport = network.AddEndpoint();
        const LogLines log;
        LockstepRuntimeOptions options;
        options.layout = MakeLayout();
        const LockstepRuntime runtime(transport, std::move(options));
        EXPECT_EQ(log.Count("network session: native plugin 'rollback-stateless' registers no state callbacks"), 1u);
        EXPECT_EQ(log.Count("'n2stateful'"), 0u);
    }
}

// Issue #563: entities from a server to its clients (docs/netcode.html#entities), the two halves without a session: a link
// here hands their messages over, late or never, as the unreliable channel does: nothing older than what has arrived.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/network/EntityReplication.hpp"

using namespace N2Engine;
using namespace N2Engine::ECS;
using namespace N2Engine::Network;

namespace
{
    struct Fuel
    {
        float litres = 40.0f;
        std::int32_t grade = 95;
        Entity pump{};
        bool open = false;
        static ComponentDesc Describe()
        {
            return {.name = "NetFuel",
                    .fields = {{"litres", FieldKind::Float, offsetof(Fuel, litres)},
                               {"grade", FieldKind::Int, offsetof(Fuel, grade)},
                               {"pump", FieldKind::Entity, offsetof(Fuel, pump)},
                               {"open", FieldKind::Bool, offsetof(Fuel, open)}}};
        }
    };

    struct Link
    {
        std::uint32_t lossPercent = 0;
        std::uint32_t mostTicksLate = 0;
    };

    /// One client, and the way to it and back
    struct Machine
    {
        ClientId id = 1;
        Link link;
        Entities store;
        ClientEntityReplicator replicator;
        std::optional<Math::Vector3> observer;
        struct Packet
        {
            std::uint32_t due = 0;
            std::uint64_t order = 0;
            std::vector<std::uint8_t> bytes;
        };
        std::vector<Packet> there, back;
        std::uint64_t arrivedThere = 0, arrivedBack = 0;
    };

    class Rig
    {
    public:
        explicit Rig(const EntityReplicationOptions &options = {}) : replicator(options) {}

        Machine &Add(const Link &link = {}, const std::optional<Math::Vector3> observer = std::nullopt)
        {
            auto &machine = *machines.emplace_back(std::make_unique<Machine>());
            machine.id = static_cast<ClientId>(machines.size());
            machine.link = link;
            machine.observer = observer;
            replicator.AddClient(machine.id);
            for (const auto &message : replicator.TypeMessages())
            {
                EXPECT_TRUE(machine.replicator.OnType(message));
            }
            return machine;
        }

        /// One send tick of the server and all that arrives in it
        void Tick(const std::uint32_t ticks = 2)
        {
            tick += ticks;
            replicator.BeginTick(&store, tick);
            const auto types = replicator.TakeNewTypeMessages();
            for (const auto &machine : machines)
            {
                Machine &m = *machine;
                for (const auto &message : types)
                {
                    EXPECT_TRUE(m.replicator.OnType(message));
                }
                for (auto &message : replicator.BuildForClient(m.id, Now(), 1100, m.observer))
                {
                    EXPECT_LE(message.size(), 1100u);
                    Post(m, m.there, std::move(message));
                }
                Deliver(m.there, m.arrivedThere, [&](const auto &bytes) { EXPECT_TRUE(m.replicator.OnUpdate(m.store, bytes)); });
                m.replicator.NoteTick(tick);
                m.replicator.Show(m.store, std::nullopt, 60.0);
                if (m.replicator.AckPending())
                {
                    Post(m, m.back, m.replicator.TakeAck());
                }
                Deliver(m.back, m.arrivedBack,
                        [&](const auto &bytes)
                        {
                            const auto ack = DecodeEntityAck(bytes);
                            ASSERT_TRUE(ack.has_value());
                            EXPECT_TRUE(replicator.OnAck(m.id, *ack));
                        });
            }
        }
        void Ticks(const int count)
        {
            for (int i = 0; i < count; ++i)
            {
                Tick();
            }
        }
        [[nodiscard]] std::uint64_t Now() const { return tick * 16'667ull; }
        [[nodiscard]] Entity There(const Machine &machine, const Entity entity) const
        {
            const auto *const networked = store.Get<Networked>(entity);
            return networked != nullptr ? machine.replicator.Find(static_cast<std::uint32_t>(networked->id)) : Entity{};
        }

        Entities store;
        ServerEntityReplicator replicator;
        std::vector<std::unique_ptr<Machine>> machines;
        std::uint32_t tick = 0;
        std::mt19937 random{7};

    private:
        void Post(const Machine &machine, std::vector<Machine::Packet> &way, std::vector<std::uint8_t> bytes)
        {
            ++_order;
            if (random() % 100 < machine.link.lossPercent)
            {
                return;
            }
            const std::uint32_t late = machine.link.mostTicksLate == 0 ? 0 : random() % (machine.link.mostTicksLate + 1);
            way.push_back({tick + late, _order, std::move(bytes)});
        }

        template <typename Take>
        void Deliver(std::vector<Machine::Packet> &way, std::uint64_t &arrived, const Take &take)
        {
            std::vector<Machine::Packet> now;
            std::vector<Machine::Packet> later;
            for (Machine::Packet &packet : way)
            {
                (packet.due > tick ? later : now).push_back(std::move(packet));
            }
            way = std::move(later);
            std::ranges::sort(now, {}, [](const Machine::Packet &packet) { return std::pair(packet.due, packet.order); });
            for (const Machine::Packet &packet : now)
            {
                if (packet.order > arrived)
                {
                    arrived = packet.order;
                    take(packet.bytes);
                }
            }
        }

        std::uint64_t _order = 0;
    };

    EntityTemplate Thing(const Position &at) { return EntityTemplate().With(at).With<Networked>(); }
    std::vector<Entity> All(const Entities &store, const ComponentId type) { return store.With(std::vector{type}); }

    template <typename T>
    void ExpectSame(const Rig &rig, const Machine &machine, const Entity entity, const char *const what)
    {
        const Entity there = rig.There(machine, entity);
        ASSERT_TRUE(machine.store.IsAlive(there)) << what << " of entity " << entity.slot;
        const T *const mine = rig.store.Get<T>(entity);
        const T *const theirs = machine.store.Get<T>(there);
        ASSERT_EQ(mine != nullptr, theirs != nullptr) << what << " of entity " << entity.slot;
        if (mine == nullptr)
        {
            return;
        }
        for (const FieldDesc &field : ComponentTypes::Get(IdOf<T>()).fields)
        {
            const auto *const a = reinterpret_cast<const std::byte *>(mine) + field.offset;
            const auto *const b = reinterpret_cast<const std::byte *>(theirs) + field.offset;
            if (field.kind == FieldKind::Entity)
            {
                Entity of, ofThere;
                std::memcpy(&of, a, sizeof(of));
                std::memcpy(&ofThere, b, sizeof(ofThere));
                const Entity expected = rig.There(machine, of);
                EXPECT_EQ(machine.store.IsAlive(ofThere) ? ofThere : Entity{}, machine.store.IsAlive(expected) ? expected : Entity{})
                    << what << '.' << field.name;
                continue;
            }
            std::array<double, 4> x{}, y{};
            LoadField(field.kind, a, x);
            LoadField(field.kind, b, y);
            const double dot = x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + x[3] * y[3];
            for (std::size_t i = 0; i < ECS::FieldNumbers(field.kind); ++i)
            {
                const double other = field.kind == FieldKind::Quaternion && dot < 0.0 ? -y[i] : y[i];
                EXPECT_NEAR(x[i], other, 0.02) << what << '.' << field.name << " of entity " << entity.slot;
            }
        }
    }

    void ExpectSameWorld(const Rig &rig, const Machine &machine)
    {
        const auto networked = All(rig.store, IdOf<Networked>());
        ASSERT_EQ(machine.store.Count(), networked.size());
        for (const Entity entity : networked)
        {
            ExpectSame<Position>(rig, machine, entity, "Position");
            ExpectSame<Rotation>(rig, machine, entity, "Rotation");
            ExpectSame<Scale>(rig, machine, entity, "Scale");
            ExpectSame<Tint>(rig, machine, entity, "Tint");
            ExpectSame<Parent>(rig, machine, entity, "Parent");
            ExpectSame<Fuel>(rig, machine, entity, "NetFuel");
        }
    }

    /// As AttachSystem: what follows one that is gone goes, and the others are where that puts them
    void RunAttach(Entities &store)
    {
        for (bool again = true; again;)
        {
            again = false;
            for (const Entity entity : All(store, IdOf<Parent>()))
            {
                Position position;
                Rotation rotation;
                Scale scale;
                if (PlaceOf(store, *store.Get<Parent>(entity), position, rotation, scale) != AttachProblem::None)
                {
                    store.Destroy(entity);
                    again = true;
                    continue;
                }
                store.Set(entity, position);
                store.Set(entity, rotation);
                store.Set(entity, scale);
            }
        }
    }

    float XOf(const Machine &machine, const Entity entity) { return machine.store.Get<Position>(entity)->x; }
}

TEST(EntityReplicationTest, AnEntityComesChangesAndGoes)
{
    Rig rig;
    Machine &client = rig.Add();
    Look look;
    look.mesh = Math::UUID::Random();
    const Entity ship = rig.store.Create(Thing({1.0f, 2.0f, -3.0f}).With(Velocity{5, 0, 0}).With(look).With(Tint{1, 2.5f, 0, 1}));
    rig.store.Create(EntityTemplate().With<Position>()); // without Networked: the server's own
    rig.Tick();

    ASSERT_EQ(client.store.Count(), 1u);
    const Entity there = rig.There(client, ship);
    ASSERT_TRUE(client.store.IsAlive(there));
    EXPECT_EQ(rig.replicator.Find(static_cast<std::uint32_t>(client.store.Get<Networked>(there)->id)), ship);
    EXPECT_NEAR(client.store.Get<Position>(there)->z, -3.0f, 0.003f);
    EXPECT_EQ(*client.store.Get<Look>(there), look);
    EXPECT_EQ(client.store.Get<Tint>(there)->g, 2.5f) << "a colour over 1 is not cut";
    EXPECT_FALSE(client.store.Has<Velocity>(there)) << "the client would move it too";

    rig.store.Get<Position>(ship)->x = 8.0f;
    rig.store.Remove<Tint>(ship);
    rig.store.Set(ship, Scale{2, 2, 2});
    rig.Tick();
    EXPECT_EQ(rig.There(client, ship), there) << "the same entity";
    ExpectSameWorld(rig, client);

    rig.store.Destroy(ship);
    rig.Tick();
    EXPECT_EQ(client.store.Count(), 0u);
    EXPECT_EQ(rig.replicator.EntityCount(), 0u);
    EXPECT_EQ(rig.replicator.KnownTo(client.id), 0u);
}

TEST(EntityReplicationTest, WhatDoesNotChangeCostsNothingAndAMoveAFewBytes)
{
    Rig rig;
    rig.Add();
    std::vector<Entity> made;
    rig.store.Create(Thing({}).With<Rotation>().With<Scale>().With<Look>(), 50, &made);
    rig.Ticks(3);
    const ServerEntityStats settled = rig.replicator.Stats();
    rig.Ticks(20);
    EXPECT_EQ(rig.replicator.Stats().messagesSent, settled.messagesSent);

    rig.store.Get<Position>(made[7])->x = 0.001f; // less than half a step
    rig.Tick();
    EXPECT_EQ(rig.replicator.Stats().messagesSent, settled.messagesSent);
    rig.store.Get<Position>(made[7])->x = 100.0f;
    rig.Ticks(5);
    EXPECT_EQ(rig.replicator.Stats().messagesSent, settled.messagesSent + 1) << "it arrived, so it is said once";
    EXPECT_LE(rig.replicator.Stats().bytesSent - settled.bytesSent, 20u);
}

TEST(EntityReplicationTest, TheClientsEndWithWhatTheServerHasWhateverIsLost)
{
    for (const unsigned seed : {1u, 2u, 3u, 4u, 5u, 6u})
    {
        SCOPED_TRACE(seed);
        Rig rig;
        rig.random.seed(seed);
        ASSERT_TRUE(rig.replicator.Send("NetFuel").has_value());
        rig.Add({.lossPercent = 30, .mostTicksLate = 9});
        rig.Add({.lossPercent = 5, .mostTicksLate = 3});
        std::vector<Entity> things;
        const auto some = [&] { return static_cast<float>(static_cast<int>(rig.random() % 2000) - 1000) * 0.1f; };
        for (int round = 0; round < 400; ++round)
        {
            for (int change = 0; change < 6; ++change)
            {
                std::erase_if(things, [&](const Entity e) { return !rig.store.IsAlive(e); });
                if (things.size() < 20 || (things.size() < 60 && rig.random() % 4 == 0))
                {
                    things.push_back(rig.store.Create(Thing({some(), some(), some()})));
                    continue;
                }
                const Entity one = things[rig.random() % things.size()];
                const Entity other = things[rig.random() % things.size()];
                switch (rig.random() % 7)
                {
                case 0:
                    rig.store.Destroy(one);
                    break;
                case 1:
                    rig.store.Set(one, Fuel{some(), static_cast<std::int32_t>(rig.random()), other, rig.random() % 2 == 0});
                    break;
                case 2:
                    rig.store.Remove<Fuel>(one);
                    rig.store.Remove<Tint>(one);
                    break;
                case 3:
                    (void)Attach(rig.store, one, {.entity = other, .position = {some(), 0, 0}}); // refused when that is a circle
                    break;
                case 4:
                    rig.store.Remove<Parent>(one);
                    break;
                default:
                    if (!rig.store.Has<Parent>(one))
                    {
                        rig.store.Set(one, Position{some(), some(), some()});
                        rig.store.Set(one, Tint{0.5f, 0.25f, 1, 1});
                    }
                }
            }
            RunAttach(rig.store);
            rig.Tick();
        }
        rig.Ticks(600);
        for (const auto &machine : rig.machines)
        {
            ExpectSameWorld(rig, *machine);
        }
        EXPECT_GT(rig.replicator.Stats().messagesLost, 50u);
        const auto quiet = rig.replicator.Stats().messagesSent;
        rig.Ticks(20);
        EXPECT_EQ(rig.replicator.Stats().messagesSent, quiet) << "nothing is left to say";
        if (HasFailure())
        {
            return;
        }
    }
}

TEST(EntityReplicationTest, TheLastThingSaidGoesAgainSoonWhenItIsLost)
{
    Rig rig;
    Machine &client = rig.Add();
    const Entity one = rig.store.Create(Thing({}));
    rig.Ticks(3);
    client.link.lossPercent = 100;
    rig.store.Get<Position>(one)->x = 3.0f;
    rig.Tick();
    client.link.lossPercent = 0;
    int ticks = 0;
    for (; ticks < 60 && XOf(client, rig.There(client, one)) < 2.0f; ++ticks)
    {
        rig.Tick();
    }
    EXPECT_LE(ticks, 8) << "a quarter of a second, without a measured round trip";
}

TEST(EntityReplicationTest, OneWithARadiusIsOnlyWithTheObserversNearIt)
{
    Rig rig;
    Machine &near = rig.Add({}, Math::Vector3{0, 0, 0});
    Machine &blind = rig.Add();
    EntityTemplate small = Thing({9.0f, 0, 0});
    small.With(Networked{.radius = 10.0f});
    const Entity bush = rig.store.Create(small);
    const Entity tower = rig.store.Create(Thing({5000.0f, 0, 0}));
    rig.Tick();
    EXPECT_TRUE(rig.There(near, bush));
    EXPECT_TRUE(rig.There(near, tower));
    EXPECT_FALSE(rig.There(blind, bush));
    EXPECT_TRUE(rig.There(blind, tower));

    rig.store.Get<Position>(bush)->x = 10.5f;
    rig.Tick();
    EXPECT_TRUE(rig.There(near, bush)) << "it leaves at a tenth more than it came at";
    rig.store.Get<Position>(bush)->x = 11.5f;
    rig.Tick();
    EXPECT_FALSE(rig.There(near, bush));
    rig.store.Get<Position>(bush)->x = 10.5f;
    rig.Tick();
    EXPECT_FALSE(rig.There(near, bush));
    near.observer = Math::Vector3{3, 0, 0};
    rig.Tick();
    ASSERT_TRUE(rig.There(near, bush));
    EXPECT_NEAR(XOf(near, rig.There(near, bush)), 10.5f, 0.003f);
}

TEST(EntityReplicationTest, WhatFollowsOneThatIsSentIsSentAfterItAndMovesWithItThere)
{
    Rig rig;
    Machine &client = rig.Add({}, Math::Vector3{0, 0, 0});
    EntityTemplate cart = Thing({10, 0, 0});
    cart.With(Networked{.radius = 50.0f});
    const Entity body = rig.store.Create(cart);
    const Entity wheel = rig.store.Create(EntityTemplate().With<Position>());
    const Entity bolt = rig.store.Create(EntityTemplate().With<Position>());
    ASSERT_EQ(Attach(rig.store, wheel, {.entity = body, .position = {1, 0, 0}}), AttachProblem::None);
    ASSERT_EQ(Attach(rig.store, bolt, {.entity = wheel, .position = {0, 1, 0}}), AttachProblem::None);
    rig.Ticks(4);
    ASSERT_EQ(client.store.Count(), 3u) << "the wheel and its bolt have no Networked of their own";
    ExpectSameWorld(rig, client);

    const auto before = rig.replicator.Stats().updatesSent;
    rig.store.Get<Position>(body)->x = 20.0f;
    RunAttach(rig.store);
    rig.Tick();
    EXPECT_EQ(rig.replicator.Stats().updatesSent, before + 1) << "the wheel did not move on the cart";
    EXPECT_NEAR(XOf(client, rig.There(client, bolt)), 21.0f, 0.01f);

    // The cart goes and the wheel rolls on
    rig.store.Remove<Parent>(wheel);
    rig.store.Destroy(body);
    rig.store.Get<Networked>(wheel)->radius = 0.0f;
    rig.Ticks(3);
    EXPECT_EQ(client.store.Count(), 2u);
    ExpectSameWorld(rig, client);
}

TEST(EntityReplicationTest, AnEntityFieldMeansTheSameEntityThere)
{
    Rig rig;
    ASSERT_TRUE(rig.replicator.Send("NetFuel").has_value());
    Machine &client = rig.Add({}, Math::Vector3{0, 0, 0});
    EntityTemplate far = Thing({500, 0, 0});
    far.With(Networked{.radius = 10.0f});
    const Entity pump = rig.store.Create(far);
    const Entity car = rig.store.Create(Thing({}).With(Fuel{12.5f, -3, pump, true}));
    rig.Ticks(3);
    const Entity carThere = rig.There(client, car);
    ASSERT_TRUE(client.store.Has<Fuel>(carThere));
    EXPECT_EQ(client.store.Get<Fuel>(carThere)->pump, Entity{}) << "the client does not have the pump";
    EXPECT_EQ(client.store.Get<Fuel>(carThere)->grade, -3);
    EXPECT_TRUE(client.store.Get<Fuel>(carThere)->open);

    for (int visit = 0; visit < 2; ++visit)
    {
        rig.store.Get<Position>(pump)->x = 5.0f;
        rig.Ticks(2);
        ASSERT_TRUE(client.store.IsAlive(client.store.Get<Fuel>(carThere)->pump));
        EXPECT_EQ(client.store.Get<Fuel>(carThere)->pump, rig.There(client, pump)) << "now it has";
        rig.store.Get<Position>(pump)->x = 500.0f;
        rig.Ticks(2);
        EXPECT_FALSE(client.store.IsAlive(client.store.Get<Fuel>(carThere)->pump));
    }
}

TEST(EntityReplicationTest, WhichComponentsCanBeSent)
{
    Rig rig;
    (void)IdOf<Fuel>();
    EXPECT_TRUE(rig.replicator.Send("Position").has_value());
    EXPECT_FALSE(rig.replicator.Send("Velocity").has_value());
    EXPECT_FALSE(rig.replicator.Send("Lifetime").has_value());
    EXPECT_FALSE(rig.replicator.Send("NetFuel", -1.0f).has_value());
    std::vector<FieldDesc> many;
    for (int i = 0; i < 65; ++i)
    {
        many.push_back({"f" + std::to_string(i), FieldKind::Bool});
    }
    ComponentTypes::Register(LayOut("NetTooMany", many));
    EXPECT_FALSE(rig.replicator.Send("NetTooMany").has_value());
    EXPECT_TRUE(rig.replicator.Send("NetFuel", 0.5f).has_value());
    EXPECT_TRUE(rig.replicator.Send("NetLater").has_value()) << "it may come yet";

    Machine &client = rig.Add();
    const Entity car = rig.store.Create(Thing({}).With(Fuel{.litres = 10.3f}));
    rig.Ticks(2);
    EXPECT_EQ(client.store.Get<Fuel>(rig.There(client, car))->litres, 10.5f) << "in steps of a half";

    const ComponentId later = ComponentTypes::Register(LayOut("NetLater", {{"on", FieldKind::Bool}}));
    const std::array on{std::byte{1}};
    rig.store.Set(car, later, on);
    rig.Ticks(3);
    const Entity there = rig.There(client, car);
    ASSERT_NE(client.store.Get(there, later), nullptr);
    EXPECT_EQ(*static_cast<const std::byte *>(client.store.Get(there, later)), std::byte{1});

    Machine &joiner = rig.Add();
    rig.Ticks(2);
    EXPECT_TRUE(joiner.store.Has(rig.There(joiner, car), later)) << "told of the types as it joins";
}

TEST(EntityReplicationTest, WhenNotAllFitsNoneIsForgotten)
{
    Rig rig({.maxMessagesPerTick = 1});
    Machine &client = rig.Add();
    std::vector<Entity> made;
    rig.store.Create(Thing({}), 2000, &made);
    rig.store.Get<Networked>(made[1999])->priority = 1000.0f;
    rig.Tick();
    EXPECT_TRUE(rig.There(client, made[1999])) << "the most important first";
    EXPECT_LT(client.store.Count(), 300u);
    rig.Ticks(60);
    ASSERT_EQ(client.store.Count(), 2000u);

    // All move, all the time: none is long behind
    int oldest = 0;
    for (int round = 1; round <= 120; ++round)
    {
        for (const Entity entity : made)
        {
            rig.store.Get<Position>(entity)->x = static_cast<float>(round);
        }
        rig.Tick();
        for (std::size_t i = 0; i < made.size() && round > 40; ++i)
        {
            oldest = std::max(oldest, round - static_cast<int>(std::lround(XOf(client, rig.There(client, made[i])))));
        }
    }
    EXPECT_LT(oldest, 40);
    EXPECT_GT(rig.replicator.Stats().deferred, 0u);
}

TEST(EntityReplicationTest, ThoseShownMoveSmoothlyRestAndJump)
{
    Rig rig;
    Machine &client = rig.Add();
    const Entity one = rig.store.Create(Thing({}));
    while (rig.tick < 20)
    {
        rig.Tick(); // it rests at 0 until tick 20
    }
    const Entity there = rig.There(client, one);
    const auto at = [&](const double tick)
    {
        client.replicator.Show(client.store, tick, 60.0);
        return XOf(client, there);
    };
    const auto send = [&](const float x)
    {
        rig.tick += 2;
        rig.store.Get<Position>(one)->x = x;
        rig.replicator.BeginTick(&rig.store, rig.tick);
        for (const auto &message : rig.replicator.BuildForClient(client.id, rig.Now(), 1100, std::nullopt))
        {
            ASSERT_TRUE(client.replicator.OnUpdate(client.store, message));
        }
        ASSERT_TRUE(rig.replicator.OnAck(client.id, *DecodeEntityAck(client.replicator.TakeAck())));
    };
    send(1.0f); // at 22
    send(2.0f); // at 24
    send(3.0f); // at 26
    EXPECT_NEAR(at(15.0), 0.0f, 0.01f) << "it had not begun to move";
    EXPECT_NEAR(at(20.0), 0.0f, 0.01f);
    EXPECT_NEAR(at(21.0), 0.5f, 0.01f);
    EXPECT_NEAR(at(23.5), 1.75f, 0.01f);
    EXPECT_NEAR(at(26.0), 3.0f, 0.01f);
    EXPECT_NEAR(at(28.0), 4.0f, 0.01f) << "the server is late: it goes on";
    EXPECT_NEAR(at(300.0), 3.0f + 7.5f, 0.01f) << "for a quarter of a second";

    rig.store.Get<Networked>(one)->jump = 1;
    send(100.0f); // at 28
    EXPECT_NEAR(at(27.5), 3.0f, 0.01f) << "it does not glide there";
    EXPECT_NEAR(at(28.0), 100.0f, 0.01f);
    client.replicator.NoteTick(40);
    EXPECT_NEAR(at(35.0), 100.0f, 0.01f) << "it rests, as the later messages do not name it";
    client.store.Get<Position>(there)->x = -1.0f;
    EXPECT_EQ(at(36.0), -1.0f) << "and nothing is written until it moves again";
}

TEST(EntityReplicationTest, WhatAClientMakesOrDestroysItself)
{
    Rig rig;
    Machine &client = rig.Add();
    const Entity one = rig.store.Create(Thing({}));
    rig.Tick();
    client.store.Create(Thing({}), 3);
    const Entity own = client.store.Create(EntityTemplate().With<Position>());
    client.replicator.RemoveForeign(client.store);
    EXPECT_EQ(client.store.Count(), 2u) << "networked ones come from the server only";
    EXPECT_TRUE(client.store.IsAlive(own));
    EXPECT_EQ(client.replicator.Stats().foreignRemoved, 3u);

    client.store.Destroy(rig.There(client, one));
    rig.store.Get<Position>(one)->x = 4.0f;
    rig.Ticks(3);
    EXPECT_EQ(client.store.Count(), 1u) << "it stays away";
    rig.store.Set(one, Tint{});
    rig.Tick();
    EXPECT_EQ(client.store.Count(), 2u) << "until all of it is sent again";
}

TEST(EntityReplicationTest, NoBytesFromTheServerHurtAClient)
{
    Rig rig;
    ASSERT_TRUE(rig.replicator.Send("NetFuel").has_value());
    rig.replicator.AddClient(1);
    const Entity root = rig.store.Create(Thing({1, 2, 3}).With<Look>().With<Sprite>().With<Tint>().With(Fuel{}));
    rig.store.Create(Thing({}).With<Rotation>().With(Fuel{.pump = root}));
    rig.replicator.BeginTick(&rig.store, 5);
    const auto types = rig.replicator.TakeNewTypeMessages();
    const auto messages = rig.replicator.BuildForClient(1, 0, 1100, std::nullopt);
    ASSERT_EQ(types.size(), 1u);
    ASSERT_EQ(messages.size(), 1u);

    {
        Entities store;
        ClientEntityReplicator replicator;
        EXPECT_TRUE(replicator.OnUpdate(store, messages[0])) << "nothing is wrong with it";
        EXPECT_EQ(store.Count(), 0u) << "but NetFuel was not described yet";
        EXPECT_FALSE(replicator.AckPending());
        ASSERT_TRUE(replicator.OnType(types[0]));
        EXPECT_FALSE(replicator.OnType(types[0])) << "twice";
        EXPECT_TRUE(replicator.OnUpdate(store, messages[0]));
        EXPECT_EQ(store.Count(), 2u);
        EXPECT_TRUE(replicator.AckPending());
    }
    for (std::size_t length = 0; length < messages[0].size(); ++length)
    {
        Entities store;
        ClientEntityReplicator replicator;
        ASSERT_TRUE(replicator.OnType(types[0]));
        EXPECT_FALSE(replicator.OnUpdate(store, std::span(messages[0]).first(length))) << length;
        EXPECT_EQ(store.Count(), 0u);
    }
    for (std::size_t length = 0; length < types[0].size(); ++length)
    {
        ClientEntityReplicator replicator;
        EXPECT_FALSE(replicator.OnType(std::span(types[0]).first(length))) << length;
    }

    {
        // Gone, and then a change of the same one, in one message
        Entities store;
        ClientEntityReplicator replicator;
        ASSERT_TRUE(replicator.OnType(types[0]));
        ASSERT_TRUE(replicator.OnUpdate(store, messages[0]));
        const auto number = static_cast<std::uint8_t>(rig.store.Get<Networked>(root)->id);
        ASSERT_TRUE(replicator.Find(number));
        EXPECT_TRUE(replicator.OnUpdate(store, std::vector<std::uint8_t>{kEntityUpdateType, 2, 0, 0, 0, 6, 0, 0, 0, 2, 0,
                                                                         number, 0, number, 1 | 1 << 3, 1}));
        EXPECT_FALSE(replicator.Find(number));
        EXPECT_EQ(store.Count(), 1u);
    }

    std::mt19937 random(3);
    std::size_t taken = 0;
    for (int round = 0; round < 20000; ++round)
    {
        Entities store;
        ClientEntityReplicator replicator;
        ASSERT_TRUE(replicator.OnType(types[0]));
        ASSERT_TRUE(replicator.OnUpdate(store, messages[0]));
        auto bytes = messages[0];
        bytes[1] = 2; // the next sequence
        for (std::uint32_t change = 1 + random() % 5; change > 0; --change)
        {
            bytes[5 + random() % (bytes.size() - 5)] = static_cast<std::uint8_t>(random());
        }
        taken += replicator.OnUpdate(store, bytes) ? 1 : 0;
        replicator.Show(store, 5.0, 60.0);
        for (const Entity entity : All(store, IdOf<Position>()))
        {
            const Position &position = *store.Get<Position>(entity);
            ASSERT_TRUE(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z));
        }
    }
    EXPECT_GT(taken, 100u) << "many a change is only another value";

    EXPECT_FALSE(rig.replicator.OnAck(1, {.latest = 2, .bits = 0})) << "never sent";
    EXPECT_TRUE(rig.replicator.OnAck(1, {.latest = 1, .bits = 0xFFFFFFFFu}));
    EXPECT_FALSE(DecodeEntityAck(std::vector<std::uint8_t>{kEntityAckType, 0, 0, 0, 0, 0, 0, 0, 0}).has_value());
}

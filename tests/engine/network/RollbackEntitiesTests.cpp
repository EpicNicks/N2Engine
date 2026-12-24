// Issue #563: a scene's entities in lockstep and rollback (docs/entities.html#rollback): a session that rolls back has the
// entities of one that did not, a late joiner takes them from the snapshot and its Crowds find theirs, and between ticks
// nothing changes them. The game is the Arena of RollbackTestSupport.hpp with Crowds on its avatars, its shots and a scene
// object.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "RollbackTestSupport.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityObject.hpp"
#include "engine/network/SessionEntities.hpp"
#include "engine/rendering/Crowd.hpp"

using namespace N2Engine;
using namespace N2Engine::Network;
using namespace N2Engine::Network::Testing;
using namespace N2Engine::Network::Testing::Rollback;
using namespace N2Engine::N2Net;
using Rendering::Crowd;

namespace
{
    void SetUp(Crowd &crowd, const int start, const float lifetime)
    {
        crowd.SetStartCount(start);
        crowd.SetArea({1.0f, 1.0f, 1.0f});
        crowd.SetVelocitySpread({1.0f, 2.0f, 1.0f});
        crowd.SetLifetime(lifetime);
    }

    /// A Crowd of sparks on a child of the shot
    void AddSparks(GameObject &shot)
    {
        const GameObject::Ptr sparks = GameObject::Create("Sparks");
        SetUp(*sparks->AddComponent<Crowd>(), 12, 0.06f);
        shot.AddChild(sparks);
    }

    struct Game
    {
        explicit Game(const InputLayout &layout) : arena(2, layout)
        {
            arena.events = &events;
            for (std::uint32_t id = 1; id <= 2; ++id)
            {
                avatars.push_back(arena.world.Find(NetworkId{id})->GetGameObject().AddComponent<Crowd>());
                SetUp(*avatars.back(), 40, id == 1 ? 0.3f : 0.0f);
            }
            const GameObject::Ptr swarm = GameObject::Create("Swarm");
            swarm->SetUUID(TestUuid(900));
            scenery = swarm->AddComponent<Crowd>();
            SetUp(*scenery, 700, 0.0f);
            arena.scene->AddRootGameObject(swarm);
            arena.scene->ProcessAttachQueue();
            session = std::make_unique<SessionEntities>(arena.world);
        }

        /// As RollbackRuntime runs a tick, the systems where Application runs them
        void Step(const TickInputs &inputs)
        {
            SessionEntities::Tick tick(*session);
            if (inputs.tick % 6 == 2)
            {
                avatars[0]->Spawn(5);
            }
            ASSERT_TRUE(arena.Step(inputs));
            arena.scene->RunEntitySystems(ECS::SystemStage::Fixed, 1.0f / 60.0f);
            tick.End();
        }
        [[nodiscard]] ECS::Entities &Store() const { return *arena.scene->GetEntities(); }
        [[nodiscard]] std::uint64_t Root(const std::uint32_t tick) { return arena.Root(tick); }

        Arena arena;
        RollbackEventQueue events;
        std::vector<Crowd *> avatars;
        Crowd *scenery = nullptr;
        std::unique_ptr<SessionEntities> session;
    };

    TickInputs InputsAt(const InputLayout &layout, const std::uint32_t tick, const std::uint32_t shift = 0)
    {
        TickInputs inputs;
        inputs.tick = tick;
        inputs.inputs[0] = ScriptedInput(layout, 0, tick + shift);
        inputs.inputs[1] = ScriptedInput(layout, 1, tick + shift);
        return inputs;
    }

    WorldSnapshot Travelled(const WorldSnapshot &snapshot)
    {
        auto decoded = DeserializeWorldSnapshot(SerializeWorldSnapshot(snapshot));
        EXPECT_TRUE(decoded.has_value()) << (decoded.has_value() ? "" : decoded.error());
        return decoded.has_value() ? std::move(*decoded) : WorldSnapshot{};
    }
}

TEST(RollbackEntitiesTest, ASessionBeginsWithoutEntitiesAndItsCrowdsStartInItsFirstTick)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    Game game(layout);
    EXPECT_EQ(game.Store().Count(), 0u) << "what the Crowds made as they attached is gone";
    EXPECT_FALSE(game.Store().IsOpen());
    EXPECT_THROW(game.scenery->Spawn(1), std::logic_error);
    game.Step(InputsAt(layout, 0));
    EXPECT_EQ(game.scenery->GetCount(), 700u);
    EXPECT_EQ(game.avatars[1]->GetCount(), 40u);
    EXPECT_THROW(game.scenery->Spawn(1), std::logic_error);
    EXPECT_THROW(game.scenery->Clear(), std::logic_error);
    EXPECT_EQ(game.scenery->GetCount(), 700u);

    game.session.reset();
    EXPECT_EQ(game.scenery->Spawn(1), 1u) << "after the session, as before it";
}

TEST(RollbackEntitiesTest, ResimulatedTicksMakeTheEntitiesOfAStraightRun)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    constexpr std::uint32_t kTicks = 90;
    std::vector<std::uint64_t> roots;
    std::size_t most = 0;
    {
        Game straight(layout);
        for (std::uint32_t tick = 0; tick < kTicks; ++tick)
        {
            straight.Step(InputsAt(layout, tick));
            roots.push_back(straight.Root(tick + 1));
            most = std::max(most, straight.Store().Count());
        }
    }
    EXPECT_GT(most, 760u) << "shots made sparks";

    Game game(layout);
    WorldSnapshot snapshot;
    for (std::uint32_t tick = 0; tick < kTicks; ++tick)
    {
        ASSERT_TRUE(game.arena.rollback.Save(tick, snapshot));
        if (tick % 4 == 1)
        {
            // Six ticks on other inputs, which spawn and end other shots, then back. Now and then on the same ones, whose shots
            // the pool has again: it gives an object only to the player who had it.
            const std::uint32_t shift = tick % 16 == 5 ? 0 : 11;
            for (std::uint32_t guess = tick; guess < tick + 6; ++guess)
            {
                game.Step(InputsAt(layout, guess, shift));
            }
            const auto restored = game.arena.rollback.Restore(snapshot);
            ASSERT_TRUE(restored.has_value()) << restored.error();
            if (tick % 8 == 1)
            {
                (void)game.arena.rollback.ReleasePool(); // else the shots come out of the pool
            }
            if (tick > 0)
            {
                ASSERT_EQ(game.Root(tick), roots[tick - 1]) << "restored to tick " << tick;
            }
        }
        game.Step(InputsAt(layout, tick));
        ASSERT_EQ(game.Root(tick + 1), roots[tick]) << "tick " << tick;
        (void)game.arena.rollback.ReleaseConfirmed(tick);
    }
    EXPECT_GT(game.arena.rollback.Stats().spawnsPooled, 0u);
}

TEST(RollbackEntitiesTest, ADespawnedObjectsEntitiesGoWithItAndComeBackWithIt)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    Game game(layout);
    game.Step(InputsAt(layout, 0));
    const std::size_t before = game.Store().Count();
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(1, snapshot));
    {
        SessionEntities::Tick tick(*game.session);
        ASSERT_TRUE(game.arena.rollback.Despawn(NetworkId{2}, 1));
        tick.End();
    }
    EXPECT_EQ(game.Store().Count(), before - 40);
    EXPECT_EQ(game.avatars[1]->GetCount(), 0u);
    ASSERT_TRUE(game.arena.rollback.Restore(snapshot).has_value());
    EXPECT_EQ(game.avatars[1]->GetCount(), 40u);
    EXPECT_EQ(game.Store().Count(), before);
}

TEST(RollbackEntitiesTest, ALateJoinerHasTheEntitiesAndEachCrowdItsOwn)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    Game host(layout);
    std::uint32_t tick = 0;
    // To a tick that has a shot in flight
    for (; tick < 37 || host.arena.world.Count() < 3; ++tick)
    {
        ASSERT_LT(tick, 100u);
        host.Step(InputsAt(layout, tick));
    }
    WorldSnapshot snapshot;
    ASSERT_TRUE(host.arena.rollback.Save(tick, snapshot));
    const WorldSnapshot travelled = Travelled(snapshot);
    EXPECT_EQ(travelled.entities.owners, snapshot.entities.owners);

    Game joiner(layout);
    {
        const SessionEntities::Tick changing(*joiner.session);
        const auto joined = joiner.arena.rollback.RestoreForJoin(travelled);
        ASSERT_TRUE(joined.has_value()) << joined.error();
        EXPECT_GT(joined->spawned, 0u);
    }
    EXPECT_EQ(joiner.Root(tick), host.Root(tick));
    EXPECT_EQ(joiner.scenery->GetCount(), 700u);
    EXPECT_EQ(joiner.avatars[0]->GetCount(), host.avatars[0]->GetCount());
    const auto sparks = [](Game &game)
    {
        std::vector<std::size_t> counts;
        for (const auto &entry : game.arena.world.Objects())
        {
            for (const GameObject::Ptr &child : entry.second->GetGameObject().GetChildrenRecursive())
            {
                counts.push_back(child->GetComponent<Crowd>()->GetCount());
            }
        }
        return counts;
    };
    EXPECT_FALSE(sparks(host).empty());
    EXPECT_EQ(sparks(joiner), sparks(host));

    for (const std::uint32_t end = tick + 60; tick < end; ++tick)
    {
        host.Step(InputsAt(layout, tick));
        joiner.Step(InputsAt(layout, tick));
        ASSERT_EQ(joiner.Root(tick + 1), host.Root(tick + 1)) << "tick " << tick;
    }
}

TEST(RollbackEntitiesTest, ACrowdThatIsGoneOnTheOtherMachinesGetsNoEntitiesHere)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    Game host(layout);
    host.Step(InputsAt(layout, 0));
    {
        SessionEntities::Tick tick(*host.session);
        ASSERT_TRUE(host.arena.scene->DestroyGameObject(host.scenery->GetGameObject().shared_from_this()));
        host.arena.scene->ProcessDestroyed();
        tick.End();
    }
    WorldSnapshot snapshot;
    ASSERT_TRUE(host.arena.rollback.Save(2, snapshot));

    Game joiner(layout);
    {
        const SessionEntities::Tick changing(*joiner.session);
        ASSERT_TRUE(joiner.arena.rollback.RestoreForJoin(Travelled(snapshot)).has_value());
    }
    for (std::uint32_t tick = 2; tick < 10; ++tick)
    {
        host.Step(InputsAt(layout, tick));
        joiner.Step(InputsAt(layout, tick));
        ASSERT_EQ(joiner.Root(tick + 1), host.Root(tick + 1)) << "tick " << tick;
    }
    EXPECT_EQ(joiner.scenery->GetCount(), 0u);
}

TEST(RollbackEntitiesTest, ASnapshotWhoseEntitiesDoNotFitIsRefused)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    Game host(layout);
    host.Step(InputsAt(layout, 0));
    WorldSnapshot snapshot;
    ASSERT_TRUE(host.arena.rollback.Save(1, snapshot));
    const WorldSnapshot good = Travelled(snapshot);
    const auto refusal = [&](const WorldSnapshot &from)
    {
        Game joiner(layout);
        const SessionEntities::Tick changing(*joiner.session);
        const auto joined = joiner.arena.rollback.RestoreForJoin(from);
        return joined.has_value() ? std::string("(taken)") : joined.error();
    };
    EXPECT_EQ(refusal(good), "(taken)");
    EXPECT_EQ(refusal(Travelled(good)), "(taken)") << "written again as it came";

    WorldSnapshot unknown = good;
    unknown.entities.store.types[0].name = "Nobody.Has";
    EXPECT_NE(refusal(unknown).find("no entity component 'Nobody.Has' here"), std::string::npos);
    WorldSnapshot owned = good;
    owned.entities.owners[0].group = 4000;
    EXPECT_NE(refusal(owned).find("an owner's group is not there"), std::string::npos);
    // Damage that survives the way (the checksum is of the damaged bytes)
    WorldSnapshot twice = good;
    twice.entities.store.freeSlots.push_back(0);
    EXPECT_NE(refusal(Travelled(twice)).find("a free slot is in use"), std::string::npos);
}

namespace
{
    /// A game whose scene has a ship and its flag as entities, and nothing else that makes some
    struct ShipGame
    {
        explicit ShipGame(const InputLayout &layout, const bool attach = true) : arena(2, layout, AddShip, attach)
        {
            arena.events = &events;
        }
        static void AddShip(Scene &scene)
        {
            const GameObject::Ptr ship = GameObject::Create("Ship");
            ship->CreatePositionable();
            ship->GetPositionable()->SetPosition({3, 0, 0});
            ship->AddComponent<ECS::EntityObject>()->SetComponents({{"Velocity", {60, 0, 0}}, {"Lifetime", {{"seconds", 0.2}}}});
            const GameObject::Ptr flag = GameObject::Create("Flag");
            ship->AddChild(flag, false);
            flag->CreatePositionable();
            flag->GetPositionable()->SetLocalPosition({0, 2, 0});
            scene.AddRootGameObject(ship);
        }
        void Begin() { session = std::make_unique<SessionEntities>(arena.world); }
        void Step(const InputLayout &layout, const std::uint32_t tick)
        {
            SessionEntities::Tick around(*session);
            ASSERT_TRUE(arena.Step(InputsAt(layout, tick)));
            arena.scene->RunEntitySystems(ECS::SystemStage::Fixed, 1.0f / 60.0f);
            around.End();
        }
        [[nodiscard]] ECS::Entities &Store() const { return *arena.scene->GetEntities(); }
        [[nodiscard]] float FlagX() const
        {
            const auto flags = Store().With(std::vector{ECS::IdOf<ECS::Parent>()});
            return flags.size() == 1 ? Store().Get<ECS::Position>(flags.front())->x : -1.0f;
        }

        Arena arena;
        RollbackEventQueue events;
        std::unique_ptr<SessionEntities> session;
    };
}

TEST(RollbackEntitiesTest, TheScenesOwnEntitiesBeginWithTheFirstTick)
{
    const ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    ShipGame played(layout); // for a while before the session
    EXPECT_EQ(played.arena.scene->CountAuthoredEntities(), 2u);
    for (int i = 0; i < 5; ++i)
    {
        played.arena.scene->RunEntitySystems(ECS::SystemStage::Fixed, 1.0f / 60.0f);
    }
    EXPECT_FLOAT_EQ(played.FlagX(), 8.0f);
    std::vector<std::string> logged;
    const auto listener = Logger::logEvent += [&logged](const std::string_view message, Logger::LogLevel) { logged.emplace_back(message); };
    played.Begin();
    Logger::logEvent -= listener;
    EXPECT_TRUE(std::ranges::none_of(logged, [](const std::string &one) { return one.find("are gone") != std::string::npos; }))
        << "they come back";
    EXPECT_EQ(played.Store().Count(), 0u);

    ShipGame fresh(layout, false); // begins before its scene ever ran
    fresh.Begin();
    EXPECT_EQ(fresh.Store().Count(), 0u);

    WorldSnapshot before;
    ASSERT_TRUE(played.arena.rollback.Save(0, before));
    std::vector<std::uint64_t> roots;
    for (std::uint32_t tick = 0; tick < 20; ++tick)
    {
        played.Step(layout, tick);
        fresh.Step(layout, tick);
        if (tick == 0)
        {
            EXPECT_FLOAT_EQ(played.FlagX(), 4.0f) << "from where the scene file has it";
        }
        roots.push_back(played.arena.Root(tick + 1));
        ASSERT_EQ(fresh.arena.Root(tick + 1), roots.back()) << "tick " << tick;
    }
    EXPECT_EQ(played.Store().Count(), 0u) << "its time was up, and they are not made again";

    // Back to before the first tick, which makes them again
    ASSERT_TRUE(played.arena.rollback.Restore(before).has_value());
    EXPECT_EQ(played.Store().Count(), 0u);
    for (std::uint32_t tick = 0; tick < 20; ++tick)
    {
        played.Step(layout, tick);
        ASSERT_EQ(played.arena.Root(tick + 1), roots[tick]) << "tick " << tick;
    }

    // A late joiner has them from the snapshot, and only once
    ShipGame host(layout);
    host.Begin();
    host.Step(layout, 0);
    WorldSnapshot snapshot;
    ASSERT_TRUE(host.arena.rollback.Save(1, snapshot));
    ShipGame joiner(layout);
    joiner.Begin();
    {
        const SessionEntities::Tick changing(*joiner.session);
        ASSERT_TRUE(joiner.arena.rollback.RestoreForJoin(Travelled(snapshot)).has_value());
    }
    EXPECT_EQ(joiner.arena.Root(1), host.arena.Root(1));
    joiner.Step(layout, 1);
    host.Step(layout, 1);
    EXPECT_EQ(joiner.arena.Root(2), host.arena.Root(2));
    EXPECT_EQ(joiner.Store().Count(), 2u);
}

TEST(RollbackEntitiesTest, ANetworkedPrefabWithAnEntityObjectIsRefused)
{
    const ShotPrefab prefab([](GameObject &shot)
    {
        const GameObject::Ptr child = GameObject::Create("Trail");
        child->AddComponent<ECS::EntityObject>();
        shot.AddChild(child);
    });
    Arena arena(2, MakeLayout());
    const auto spawned = arena.rollback.Spawn(kShotPrefab, ClientId{1}, 0);
    ASSERT_FALSE(spawned.has_value());
    EXPECT_NE(spawned.error().find("has an EntityObject"), std::string::npos) << spawned.error();
}

TEST(RollbackEntitiesTest, ADifferenceInOneEntityIsInTheHashByName)
{
    const ShotPrefab prefab(AddSparks);
    const InputLayout layout = MakeLayout();
    Game a(layout);
    Game b(layout);
    a.Step(InputsAt(layout, 0));
    b.Step(InputsAt(layout, 0));
    ASSERT_EQ(a.Root(1), b.Root(1));
    const ECS::ComponentId position = ECS::IdOf<ECS::Position>();
    const ECS::Entity last = b.Store().Chunks(std::vector{position}).back().Handles().back();
    b.Store().Get<ECS::Position>(last)->y += 0.001f;
    EXPECT_NE(a.Root(1), b.Root(1));
    EXPECT_EQ(DescribeHashedField(b.arena.world, b.arena.rollback.Layouts(), kPhysicsObjectId, kEntitiesFieldId), "<entities>");
}

// Issue #563: an entity store saved, restored and hashed (docs/entities.html#rollback). A store that went back does again
// what the one that did not go back does, handle by handle; a state from another machine is checked before it is taken.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntitiesSnapshot.hpp"
#include "engine/jobs/WorkerPool.hpp"

using namespace N2Engine::ECS;
using N2Engine::Jobs::WorkerPool;

namespace
{
    struct Counter
    {
        bool odd = false; // three bytes that no field describes follow
        std::int32_t ticks = 0;
        static ComponentDesc Describe()
        {
            return {.name = "SnapshotTest.Counter",
                    .fields = {{"odd", FieldKind::Bool, offsetof(Counter, odd)},
                               {"ticks", FieldKind::Int, offsetof(Counter, ticks)}}};
        }
    };
    struct Seen
    {
        float value = 0.0f;
        static ComponentDesc Describe() { return {.name = "SnapshotTest.Seen", .fields = {{"value", FieldKind::Float, 0}}}; }
    };

    /// A small game: entities move, count, split, lose a component and die, all through commands
    void AddGame(Entities &store)
    {
        AddBuiltInSystems(store);
        store.AddSystem({.name = "SnapshotTest.Live",
                         .writes = {IdOf<Counter>()},
                         .reads = {IdOf<Position>()},
                         .update = [](const ChunkView &chunk)
                         {
                             const auto counters = chunk.Write<Counter>();
                             for (std::size_t i = 0; i < chunk.Count(); ++i)
                             {
                                 const Entity self = chunk.Handles()[i];
                                 Counter &counter = counters[i];
                                 counter.odd = !counter.odd;
                                 const std::uint32_t mix = (static_cast<std::uint32_t>(++counter.ticks) * 7 + self.slot) % 23;
                                 if (mix == 3 && self.slot % 2 == 0)
                                 {
                                     chunk.Commands().Create(EntityTemplate().With<Counter>().With(Position{1.0f, 2.0f, 3.0f}));
                                 }
                                 else if (mix == 5 && self.slot % 3 == 0)
                                 {
                                     chunk.Commands().Destroy(self);
                                 }
                                 else if (mix == 9)
                                 {
                                     chunk.Commands().Set(self, Velocity{1.0f, 0.0f, 0.5f});
                                 }
                             }
                         }});
    }

    void Fill(Entities &store, EntityGroup &group)
    {
        store.Create(EntityTemplate().With<Counter>().With<Position>(), 900);
        group.MoveTo(store);
        group.Counter() = 17;
        store.Create(EntityTemplate().With<Counter>().With<Position>().With(Velocity{0.0f, 1.0f, 0.0f}), 1500, nullptr,
                     group.Number());
    }

    struct Game
    {
        explicit Game(const unsigned workers = 0) : pool(workers, std::chrono::nanoseconds(0))
        {
            AddGame(store);
            Fill(store, group);
        }
        void Run(const int ticks)
        {
            for (int i = 0; i < ticks; ++i)
            {
                store.Run(SystemStage::Fixed, 1.0f / 60.0f, pool);
            }
        }
        [[nodiscard]] std::uint64_t Hash() const { return store.HashSimulatedState(pool).value_or(0); }

        mutable WorkerPool pool;
        Entities store;
        EntityGroup group;
    };

    /// As a snapshot is when it has travelled: its types are descriptions, here in the opposite order
    EntitiesSnapshot Travelled(EntitiesSnapshot snapshot)
    {
        std::vector<ComponentId> types;
        for (const EntitiesSnapshot::Kind &kind : snapshot.kinds)
        {
            types.insert(types.end(), kind.types.begin(), kind.types.end());
        }
        std::ranges::sort(types, std::greater<>());
        types.erase(std::unique(types.begin(), types.end()), types.end());
        for (const ComponentId type : types)
        {
            snapshot.types.push_back(ComponentTypes::Get(type));
        }
        for (EntitiesSnapshot::Kind &kind : snapshot.kinds)
        {
            for (ComponentId &type : kind.types)
            {
                type.index = static_cast<std::uint32_t>(std::ranges::find(types, type) - types.begin());
            }
        }
        snapshot.describesTypes = true;
        return snapshot;
    }
}

TEST(EntitiesSnapshotTest, WhatHappensAfterARestoreIsWhatHappenedTheFirstTime)
{
    for (const unsigned workers : {0u, 3u})
    {
        Game game(workers);
        game.Run(20);
        const std::uint64_t atTwenty = game.Hash();
        const std::size_t count = game.store.Count();
        EntitiesSnapshot snapshot;
        game.store.Save(snapshot, game.pool);

        std::vector<std::uint64_t> first;
        for (int i = 0; i < 30; ++i)
        {
            game.Run(1);
            first.push_back(game.Hash());
        }
        EXPECT_NE(first.front(), atTwenty);

        ASSERT_TRUE(game.store.Restore(snapshot, false, game.pool).has_value());
        EXPECT_EQ(game.Hash(), atTwenty);
        EXPECT_EQ(game.store.Count(), count);
        EXPECT_EQ(game.group.Store(), &game.store);
        EXPECT_EQ(game.group.Counter(), 17u);
        for (const std::uint64_t expected : first)
        {
            game.Run(1);
            ASSERT_EQ(game.Hash(), expected) << workers << " workers";
        }
        EXPECT_EQ(Game().Hash(), Game(3).Hash());
    }
}

TEST(EntitiesSnapshotTest, HandlesAndValuesComeBack)
{
    WorkerPool pool(0);
    Entities store;
    std::vector<Entity> made;
    store.Create(EntityTemplate().With(Position{1.0f, 2.0f, 3.0f}), 2000, &made);
    store.Get<Position>(made[1500])->x = 42.0f;
    EXPECT_TRUE(store.Destroy(made[3]));
    EntitiesSnapshot snapshot;
    store.Save(snapshot, pool);

    const Entity later = store.Create(EntityTemplate().With<Velocity>());
    EXPECT_EQ(later.slot, made[3].slot);
    EXPECT_TRUE(store.Remove<Position>(made[7]));
    EXPECT_TRUE(store.Destroy(made[1500]));
    ASSERT_TRUE(store.Restore(snapshot, false, pool).has_value());

    EXPECT_FALSE(store.IsAlive(later));
    EXPECT_FALSE(store.IsAlive(made[3]));
    ASSERT_TRUE(store.IsAlive(made[1500]));
    EXPECT_EQ(store.Get<Position>(made[1500])->x, 42.0f);
    ASSERT_TRUE(store.Has<Position>(made[7]));
    EXPECT_EQ(store.Get<Position>(made[7])->z, 3.0f);
    EXPECT_EQ(store.Count(), 1999u);
    EXPECT_EQ(store.Create(EntityTemplate().With<Velocity>()), later) << "the same slot and generation again";

    // Back past Clear, which forgets the sets of components
    store.Clear();
    ASSERT_TRUE(store.Restore(snapshot, false, pool).has_value());
    EXPECT_EQ(store.Get<Position>(made[1500])->x, 42.0f);
}

TEST(EntitiesSnapshotTest, AGroupThatWasUndoneIsNotMistakenForTheNextOne)
{
    WorkerPool pool(0);
    Entities store;
    EntitiesSnapshot before;
    store.Save(before, pool);

    EntityGroup first;
    first.MoveTo(store);
    store.Create(EntityTemplate().With<Position>(), 5, nullptr, first.Number());
    ASSERT_TRUE(store.Restore(before, false, pool).has_value());
    EXPECT_EQ(first.Store(), nullptr);
    EXPECT_EQ(first.Count(), 0u);

    EntityGroup second;
    second.MoveTo(store);
    EXPECT_EQ(second.Number(), 1u);
    store.Create(EntityTemplate().With<Position>(), 7, nullptr, second.Number());
    EXPECT_EQ(first.Store(), nullptr) << "the number is the other's now";
    first.Reset();
    EXPECT_EQ(second.Count(), 7u);

    EntitiesSnapshot with;
    store.Save(with, pool);
    store.DestroyGroup(second.Number());
    EXPECT_EQ(second.Store(), nullptr);
    ASSERT_TRUE(store.Restore(with, false, pool).has_value());
    EXPECT_EQ(second.Store(), &store) << "its end was undone";
    EXPECT_EQ(second.Count(), 7u);
    store.StartOver();
    EXPECT_EQ(second.Store(), nullptr);
    EXPECT_EQ(store.HashSimulatedState(pool), std::nullopt);
}

TEST(EntitiesSnapshotTest, AStateFromAnotherMachineGoesOnAsItDoesThere)
{
    Game host;
    host.Run(25);
    EntitiesSnapshot snapshot;
    host.store.Save(snapshot, host.pool);

    Game joiner(2);
    joiner.Run(3);
    ASSERT_TRUE(joiner.store.Restore(Travelled(snapshot), true, joiner.pool).has_value());
    EXPECT_EQ(joiner.Hash(), host.Hash());
    EXPECT_EQ(joiner.group.Store(), nullptr) << "whose group is whose has to be said";
    joiner.group.TakeOver(joiner.store, host.group.Number());
    EXPECT_EQ(joiner.group.Count(), host.group.Count());
    EXPECT_EQ(joiner.group.Counter(), 17u);
    for (int i = 0; i < 30; ++i)
    {
        host.Run(1);
        joiner.Run(1);
        ASSERT_EQ(joiner.Hash(), host.Hash()) << i;
    }
}

TEST(EntitiesSnapshotTest, WhatNoStoreCouldHaveSavedIsRefusedAndNothingChanges)
{
    Game host;
    host.Run(25);
    EntitiesSnapshot saved;
    host.store.Save(saved, host.pool);
    const EntitiesSnapshot good = Travelled(saved);
    ASSERT_FALSE(good.freeSlots.empty());

    Game joiner;
    const std::uint64_t before = joiner.Hash();
    const auto refused = [&](const char *why, const std::function<void(EntitiesSnapshot &)> &damage)
    {
        EntitiesSnapshot bad = good;
        damage(bad);
        const auto restored = joiner.store.Restore(bad, true, joiner.pool);
        ASSERT_FALSE(restored.has_value()) << why;
        EXPECT_NE(restored.error().find(why), std::string::npos) << restored.error();
        EXPECT_EQ(joiner.Hash(), before) << why;
    };
    const auto handle = [](EntitiesSnapshot &from, const std::size_t row)
    { return reinterpret_cast<Entity *>(from.bytes.data()) + row; };

    refused("no entity component 'Nobody.Has'", [](auto &s) { s.types[0].name = "Nobody.Has"; });
    refused("has other fields here", [](auto &s) { s.types[0].fields[0].name = "other"; });
    refused("has other fields here", [](auto &s) { s.types[0].size += 4; });
    refused("a component has no description", [](auto &s) { s.kinds[0].types[0].index = 99; });
    refused("a component is twice", [](auto &s) { s.kinds[0].types.push_back(s.kinds[0].types[0]); });
    refused("a set of components is there twice", [](auto &s) { s.kinds.push_back(s.kinds[0]); });
    refused("a group that is not there", [](auto &s) { s.kinds[0].group = 77; });
    refused("a group that is not there", [](auto &s) { s.groups[1].serial = 0; });
    refused("have none is missing", [](auto &s) { s.groups.clear(); });
    refused("more entities than slots", [](auto &s) { s.kinds[0].rows = static_cast<std::size_t>(-1); });
    refused("their size", [](auto &s) { s.kinds[0].rows -= 1; });
    refused("their size", [](auto &s) { s.bytes.pop_back(); });
    refused("two entities have one slot", [&](auto &s) { *handle(s, 1) = *handle(s, 0); });
    refused("its slot does not", [&](auto &s) { handle(s, 0)->generation += 1; });
    refused("its slot does not", [&](auto &s) { handle(s, 0)->slot = 0xFFFFFFF0u; });
    refused("a free slot is in use", [&](auto &s) { s.freeSlots[0] = handle(s, 0)->slot; });
    refused("a free slot is in use", [](auto &s) { s.freeSlots.push_back(s.freeSlots[0]); });
    refused("neither in use nor free", [](auto &s) { s.freeSlots.pop_back(); });
    refused("neither in use nor free", [](auto &s) { s.generations.push_back(1); });
    EXPECT_TRUE(joiner.store.Restore(good, true, joiner.pool).has_value());

    // A bool that is neither true nor false
    Entities one;
    static_cast<void>(one.Create(EntityTemplate().With<Counter>()));
    EntitiesSnapshot odd;
    one.Save(odd, joiner.pool);
    odd.bytes[sizeof(Entity)] = std::byte{2};
    const auto restored = joiner.store.Restore(odd, true, joiner.pool);
    ASSERT_FALSE(restored.has_value());
    EXPECT_NE(restored.error().find("yes-or-no"), std::string::npos);
}

TEST(EntitiesSnapshotTest, TheHashIsOfWhatTheTicksUse)
{
    WorkerPool pool(0);
    Entities store;
    EXPECT_EQ(store.HashSimulatedState(pool), std::nullopt);
    const Entity one = store.Create(EntityTemplate().With<Counter>().With<Seen>());
    const auto hash = [&] { return store.HashSimulatedState(pool).value(); };
    const std::uint64_t before = hash();

    // Between the fields
    reinterpret_cast<std::byte *>(store.Get<Counter>(one))[1] = std::byte{0x5A};
    EXPECT_EQ(hash(), before);
    store.Get<Counter>(one)->ticks = 1;
    EXPECT_NE(hash(), before);
    store.Get<Counter>(one)->ticks = 0;
    EXPECT_EQ(hash(), before);

    // Only a system of the frame writes it: it is seen, and decides nothing
    store.Get<Seen>(one)->value = 1.0f;
    EXPECT_NE(hash(), before);
    store.AddSystem({.name = "SnapshotTest.Show",
                     .stage = SystemStage::Frame,
                     .writes = {IdOf<Seen>()},
                     .reads = {IdOf<Counter>()},
                     .update = [](const ChunkView &) {}});
    const std::uint64_t shown = hash();
    store.Get<Seen>(one)->value = 2.0f;
    EXPECT_EQ(hash(), shown);
    EXPECT_TRUE(store.FrameWritesOfTickState().empty());

    // Until a fixed system uses it
    store.AddSystem({.name = "SnapshotTest.Use", .reads = {IdOf<Seen>()}, .update = [](const ChunkView &) {}});
    EXPECT_NE(hash(), shown);
    EXPECT_EQ(store.FrameWritesOfTickState(),
              std::vector<std::string>{"the frame system SnapshotTest.Show writes SnapshotTest.Seen, which the fixed system "
                                       "SnapshotTest.Use uses"});

    // A handle that was given out and is gone counts: it decides the next one
    const std::uint64_t now = hash();
    store.Destroy(store.Create(EntityTemplate().With<Counter>().With<Seen>()));
    EXPECT_NE(hash(), now);
}

// AttachSystem is in every store. A game that spins its entities per frame, and attaches none, is not bothered by it.
TEST(EntitiesSnapshotTest, WhatAttachingWritesCountsOnceSomethingIsAttached)
{
    WorkerPool pool(0);
    Entities store;
    AddBuiltInSystems(store);
    store.AddSystem({.name = "SnapshotTest.Spin", .stage = SystemStage::Frame, .writes = {IdOf<Rotation>()},
                     .update = [](const ChunkView &) {}});
    const Entity one = store.Create(EntityTemplate().With<Position>().With<Rotation>());
    const auto hash = [&] { return store.HashSimulatedState(pool).value(); };
    const std::uint64_t before = hash();
    store.Get<Rotation>(one)->x = 0.5f;
    EXPECT_EQ(hash(), before);
    EXPECT_TRUE(store.FrameWritesOfTickState().empty());

    store.Create(EntityTemplate().With<Parent>({.entity = one}));
    const std::uint64_t attached = hash();
    store.Get<Rotation>(one)->x = 0.25f;
    EXPECT_NE(hash(), attached) << "it turns the child's place";
    EXPECT_EQ(store.FrameWritesOfTickState(),
              std::vector<std::string>{"the frame system SnapshotTest.Spin writes Rotation, which the fixed system AttachSystem uses"});
}

TEST(EntitiesSnapshotTest, AClosedStoreKeepsItsEntities)
{
    WorkerPool pool(0);
    Entities store;
    const Entity one = store.Create(EntityTemplate().With(Position{1.0f, 0.0f, 0.0f}).With<Velocity>());
    store.AddSystem({.name = "SnapshotTest.Hide",
                     .stage = SystemStage::Frame,
                     .reads = {IdOf<Position>()},
                     .update = [](const ChunkView &chunk) { chunk.Commands().Destroy(chunk.Handles()[0]); }});
    store.SetOpen(false);
    EXPECT_THROW(static_cast<void>(store.Create(EntityTemplate().With<Position>())), std::logic_error);
    EXPECT_THROW(store.Destroy(one), std::logic_error);
    EXPECT_THROW(store.Set(one, Position{}), std::logic_error);
    EXPECT_THROW(store.Remove<Position>(one), std::logic_error);
    EXPECT_THROW(static_cast<void>(store.NewGroup()), std::logic_error);
    EXPECT_THROW(store.Clear(), std::logic_error);
    EXPECT_NO_THROW(store.Run(SystemStage::Frame, 0.016f, pool));
    EXPECT_TRUE(store.IsAlive(one));
    EXPECT_EQ(store.Get<Position>(one)->x, 1.0f);
    store.SetOpen(true);
    store.Run(SystemStage::Frame, 0.016f, pool);
    EXPECT_FALSE(store.IsAlive(one));
}

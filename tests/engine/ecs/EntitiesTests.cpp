// Issue #563: the entity store (docs/entities.html). What a store holds is a function of the calls made on it, whatever
// the number of workers; a stale handle never reaches another entity; a system cannot touch what it did not name.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"

using namespace N2Engine::ECS;
using N2Engine::Jobs::WorkerPool;

namespace
{
    struct Health
    {
        std::int32_t points = 100;
        bool shielded = true;
        Entity target;
        static ComponentDesc Describe()
        {
            return {.name = "EntitiesTest.Health",
                    .fields = {{"points", FieldKind::Int, offsetof(Health, points)},
                               {"shielded", FieldKind::Bool, offsetof(Health, shielded)},
                               {"target", FieldKind::Entity, offsetof(Health, target)}}};
        }
    };

    struct Large
    {
        float values[256] = {};
        static ComponentDesc Describe() { return {.name = "EntitiesTest.Large"}; }
    };

    struct alignas(16) Aligned
    {
        float x = 1.0f, y = 2.0f, z = 3.0f, w = 4.0f;
        static ComponentDesc Describe() { return {.name = "EntitiesTest.Aligned", .fields = {{"v", FieldKind::Vector4, 0}}}; }
    };

    ComponentDesc Plain(const char *name)
    {
        return {.name = name, .size = 8, .alignment = 4, .fields = {{"a", FieldKind::Float, 0}, {"b", FieldKind::Float, 4}}};
    }

    // Every entity a system sees, with its place: the order is part of what must not change
    std::vector<std::pair<Entity, float>> Positions(Entities &entities)
    {
        std::vector<std::pair<Entity, float>> all;
        entities.AddSystem({.name = "EntitiesTest.Collect",
                            .stage = SystemStage::Frame,
                            .reads = {IdOf<Position>()},
                            .update =
                                [&all](const ChunkView &chunk)
                            {
                                for (std::size_t i = 0; i < chunk.Count(); ++i)
                                {
                                    all.emplace_back(chunk.Handles()[i], chunk.Read<Position>()[i].x);
                                }
                            },
                            .serial = true});
        WorkerPool none(0);
        entities.Run(SystemStage::Frame, 0.0f, none);
        entities.RemoveSystem("EntitiesTest.Collect");
        return all;
    }
}

TEST(EntityTypesTest, AWrongDescriptionIsRefusedAndTheSameOneAgainIsNot)
{
    const ComponentId id = ComponentTypes::Register(Plain("EntityTypesTest.Same"));
    EXPECT_TRUE(id.IsValid());
    EXPECT_EQ(ComponentTypes::Register(Plain("EntityTypesTest.Same")), id);
    EXPECT_EQ(ComponentTypes::Find("EntityTypesTest.Same"), id);
    EXPECT_FALSE(ComponentTypes::Find("EntityTypesTest.Nobody").IsValid());
    EXPECT_EQ(ComponentTypes::Get(id).defaults, std::vector<std::byte>(8));
    EXPECT_THROW(static_cast<void>(ComponentTypes::Get(ComponentId{})), std::out_of_range);

    const auto refused = [](const auto &change)
    {
        ComponentDesc desc = Plain("EntityTypesTest.Wrong");
        change(desc);
        EXPECT_THROW(ComponentTypes::Register(desc), std::invalid_argument);
        EXPECT_FALSE(ComponentTypes::Find("EntityTypesTest.Wrong").IsValid());
    };
    refused([](ComponentDesc &d) { d.name = "EntityTypesTest.Same"; d.fields[0].name = "other"; });
    refused([](ComponentDesc &d) { d.name.clear(); });
    refused([](ComponentDesc &d) { d.size = 0; });
    refused([](ComponentDesc &d) { d.size = ComponentTypes::kMaxSize + 4; });
    refused([](ComponentDesc &d) { d.alignment = 3; });
    refused([](ComponentDesc &d) { d.alignment = 32; d.size = 32; });
    refused([](ComponentDesc &d) { d.alignment = 16; });
    refused([](ComponentDesc &d) { d.defaults.resize(4); });
    refused([](ComponentDesc &d) { d.fields[1].offset = 6; });
    refused([](ComponentDesc &d) { d.fields[1].offset = 8; });
    refused([](ComponentDesc &d) { d.fields[1].offset = static_cast<std::size_t>(-4); });
    refused([](ComponentDesc &d) { d.fields[1].offset = 0; });
    refused([](ComponentDesc &d) { d.fields[1].name = "a"; });
    refused([](ComponentDesc &d) { d.fields[1].name.clear(); });
}

TEST(EntitiesTest, AnEntityHasTheValuesItWasMadeWith)
{
    Entities entities;
    const Entity plain = entities.Create(EntityTemplate().With<Position>({1, 2, 3}).With<Health>().With<Aligned>());
    ASSERT_TRUE(entities.IsAlive(plain));
    EXPECT_EQ(entities.Get<Position>(plain)->z, 3.0f);
    EXPECT_EQ(entities.Get<Health>(plain)->points, 100);
    EXPECT_TRUE(entities.Get<Health>(plain)->shielded);
    EXPECT_EQ(entities.Get<Aligned>(plain)->w, 4.0f);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(entities.Get<Aligned>(plain)) % alignof(Aligned), 0u);
    EXPECT_EQ(entities.Get<Velocity>(plain), nullptr);

    // Defaults by id, as a caller with no C++ type has them; and bytes no field covers are zero
    const Entity byId = entities.Create(EntityTemplate().With(IdOf<Rotation>()).With(IdOf<Health>()));
    EXPECT_EQ(entities.Get<Rotation>(byId)->w, 1.0f);
    EXPECT_EQ(entities.Get<Health>(byId)->points, 100);
    std::byte gap[3];
    std::memcpy(gap, static_cast<const std::byte *>(entities.Get(byId, IdOf<Health>())) + offsetof(Health, shielded) + 1, 3);
    EXPECT_TRUE(std::ranges::all_of(gap, [](const std::byte b) { return b == std::byte{0}; }));

    EXPECT_TRUE(entities.IsAlive(entities.Create({}))) << "an entity may have no component";
    EXPECT_THROW(EntityTemplate().With(IdOf<Position>(), std::vector<std::byte>(4)), std::invalid_argument);
}

TEST(EntitiesTest, AStaleHandleNamesNobody)
{
    Entities entities;
    const Entity first = entities.Create(EntityTemplate().With<Position>());
    EXPECT_FALSE(entities.IsAlive({}));
    EXPECT_FALSE(entities.IsAlive({99, 1}));
    EXPECT_TRUE(entities.Destroy(first));
    EXPECT_FALSE(entities.Destroy(first));
    const Entity second = entities.Create(EntityTemplate().With<Position>());
    EXPECT_EQ(second.slot, first.slot);
    EXPECT_NE(second, first);
    EXPECT_FALSE(entities.IsAlive(first));
    EXPECT_EQ(entities.Get<Position>(first), nullptr);
    EXPECT_FALSE(entities.Set(first, Position{}));
    EXPECT_FALSE(entities.Remove<Position>(first));

    entities.Clear();
    EXPECT_EQ(entities.Count(), 0u);
    EXPECT_FALSE(entities.IsAlive(second));
    const Entity third = entities.Create({});
    EXPECT_NE(third, first);
    EXPECT_NE(third, second);
}

TEST(EntitiesTest, AddingAndRemovingAComponentKeepsTheOthers)
{
    Entities entities;
    std::vector<Entity> all;
    entities.Create(EntityTemplate().With<Position>().With<Velocity>(), 5, &all);
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        entities.Get<Position>(all[i])->x = static_cast<float>(i);
    }
    EXPECT_TRUE(entities.Set(all[1], Lifetime{7}));
    EXPECT_TRUE(entities.Remove<Velocity>(all[3]));
    EXPECT_FALSE(entities.Remove<Velocity>(all[3]));
    EXPECT_TRUE(entities.Set(all[4], Position{40, 0, 0}));
    // From a row of the store itself, which moves
    EXPECT_TRUE(entities.Set(all[0], IdOf<Scale>(), std::as_bytes(std::span<const Position, 1>(entities.Get<Position>(all[4]), 1))));

    EXPECT_EQ(entities.Get<Lifetime>(all[1])->seconds, 7.0f);
    EXPECT_EQ(entities.Get<Scale>(all[0])->x, 40.0f);
    const std::vector<float> expected{0, 1, 2, 3, 40};
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        EXPECT_EQ(entities.Get<Position>(all[i])->x, expected[i]);
        EXPECT_EQ(entities.Has<Velocity>(all[i]), i != 3);
    }
    EXPECT_EQ(entities.Count(), 5u);
}

TEST(EntitiesTest, RandomChangesAgreeWithAPlainMap)
{
    struct Known
    {
        std::map<ComponentId, float> values; // the first float of each component
    };
    Entities entities;
    std::vector<std::pair<Entity, Known>> known;
    std::vector<Entity> gone;
    std::mt19937 random(563);
    const auto pick = [&random](const std::size_t below) { return static_cast<std::size_t>(random() % below); };
    const auto change = [&](Entity entity, Known &of, const auto &value, const float first)
    {
        using T = std::remove_cvref_t<decltype(value)>;
        ASSERT_TRUE(entities.Set(entity, value));
        of.values[IdOf<T>()] = first;
    };
    for (int step = 0; step < 20000; ++step)
    {
        const float number = static_cast<float>(step);
        const std::size_t what = pick(10);
        if (known.empty() || what < 3)
        {
            Known fresh;
            fresh.values[IdOf<Position>()] = number;
            known.emplace_back(entities.Create(EntityTemplate().With<Position>({number, 0, 0})), fresh);
            continue;
        }
        const std::size_t index = pick(known.size());
        auto &[entity, of] = known[index];
        if (what < 5)
        {
            ASSERT_TRUE(entities.Destroy(entity));
            gone.push_back(entity);
            known.erase(known.begin() + static_cast<std::ptrdiff_t>(index));
        }
        else if (what == 5)
        {
            change(entity, of, Velocity{number, 0, 0}, number);
        }
        else if (what == 6)
        {
            change(entity, of, Scale{number, 0, 0}, number);
        }
        else if (what == 7)
        {
            Large large;
            large.values[0] = number;
            change(entity, of, large, number);
        }
        else
        {
            const ComponentId type = what == 8 ? IdOf<Velocity>() : IdOf<Position>();
            ASSERT_EQ(entities.Remove(entity, type), of.values.erase(type) == 1);
        }
    }
    ASSERT_EQ(entities.Count(), known.size());
    std::set<Entity> distinct;
    for (const auto &[entity, of] : known)
    {
        ASSERT_TRUE(distinct.insert(entity).second);
        for (const ComponentId type : {IdOf<Position>(), IdOf<Velocity>(), IdOf<Scale>(), IdOf<Large>()})
        {
            const auto *value = static_cast<const float *>(entities.Get(entity, type));
            const auto it = of.values.find(type);
            ASSERT_EQ(value != nullptr, it != of.values.end());
            if (value != nullptr)
            {
                ASSERT_EQ(*value, it->second);
            }
        }
    }
    for (const Entity entity : gone)
    {
        ASSERT_FALSE(entities.IsAlive(entity));
    }
}

TEST(EntitiesTest, MemoryIsGivenBackWhenEntitiesGo)
{
    Entities entities;
    std::vector<Entity> all;
    entities.Create(EntityTemplate().With<Position>().With<Velocity>(), 10000, &all);
    // 32 bytes each
    EXPECT_LT(entities.MemoryBytes(), std::size_t{10000} * 32 + 2 * Entities::kChunkBytes);
    for (const Entity entity : all)
    {
        entities.Destroy(entity);
    }
    EXPECT_LE(entities.MemoryBytes(), Entities::kChunkBytes);
}

TEST(EntitySystemTest, ASystemSeesExactlyTheEntitiesItAskedFor)
{
    Entities entities;
    const Entity moving = entities.Create(EntityTemplate().With<Position>().With<Velocity>());
    const Entity still = entities.Create(EntityTemplate().With<Position>());
    const Entity dying = entities.Create(EntityTemplate().With<Position>().With<Velocity>().With<Lifetime>());
    std::vector<Entity> seen;
    const auto see = [&seen](const ChunkView &chunk) { seen.insert(seen.end(), chunk.Handles().begin(), chunk.Handles().end()); };
    entities.AddSystem({.name = "with", .reads = {IdOf<Position>(), IdOf<Velocity>()}, .update = see, .serial = true});
    WorkerPool pool(2);
    entities.Run(SystemStage::Fixed, 0.1f, pool);
    EXPECT_EQ(seen, (std::vector{moving, dying}));

    seen.clear();
    EXPECT_TRUE(entities.RemoveSystem("with"));
    EXPECT_FALSE(entities.RemoveSystem("with"));
    entities.AddSystem({.name = "without", .reads = {IdOf<Position>()}, .without = {IdOf<Lifetime>()}, .update = see, .serial = true});
    entities.Run(SystemStage::Frame, 0.1f, pool);
    EXPECT_TRUE(seen.empty()) << "another stage";
    entities.Run(SystemStage::Fixed, 0.1f, pool);
    EXPECT_EQ(seen, (std::vector{moving, still}));
}

TEST(EntitySystemTest, SystemsRunByOrderThenAsAdded)
{
    Entities entities;
    entities.Create(EntityTemplate().With<Position>());
    AddBuiltInSystems(entities);
    std::string ran;
    const auto add = [&](const char *name, const int order)
    {
        entities.AddSystem({.name = name, .order = order, .reads = {IdOf<Position>()},
                            .update = [&ran, name](const ChunkView &) { ran += name; }, .serial = true});
    };
    add("b", 0);
    add("c", 0);
    add("a", -1);
    add("z", 2000);
    WorkerPool none(0);
    entities.Run(SystemStage::Fixed, 0.1f, none);
    EXPECT_EQ(ran, "abcz");
    EXPECT_EQ(entities.SystemNames(SystemStage::Fixed),
              (std::vector<std::string>{"a", "b", "c", "SteerSystem", "MoveSystem", "MoveAttachedSystem",
                                        "LifetimeSystem", "AttachSystem", "z"}));
    EXPECT_TRUE(entities.SystemNames(SystemStage::Frame).empty());
}

TEST(EntitySystemTest, AWrongSystemIsRefused)
{
    Entities entities;
    const auto nothing = [](const ChunkView &) {};
    const auto position = IdOf<Position>();
    entities.AddSystem({.name = "taken", .reads = {position}, .update = nothing});
    EXPECT_THROW(entities.AddSystem({.name = "taken", .reads = {position}, .update = nothing}), std::invalid_argument);
    EXPECT_THROW(entities.AddSystem({.name = "", .reads = {position}, .update = nothing}), std::invalid_argument);
    EXPECT_THROW(entities.AddSystem({.name = "x", .reads = {position}, .update = {}}), std::invalid_argument);
    EXPECT_THROW(entities.AddSystem({.name = "x", .without = {position}, .update = nothing}), std::invalid_argument);
    EXPECT_THROW(entities.AddSystem({.name = "x", .writes = {position}, .reads = {position}, .update = nothing}), std::invalid_argument);
    EXPECT_THROW(entities.AddSystem({.name = "x", .reads = {ComponentId{}}, .update = nothing}), std::out_of_range);
}

TEST(EntitySystemTest, ASystemCannotTouchWhatItDidNotNameNorTheStore)
{
    Entities entities;
    const Entity entity = entities.Create(EntityTemplate().With<Position>().With<Velocity>().With<Scale>());
    WorkerPool pool(2);
    const auto fails = [&](std::function<void(const ChunkView &)> update)
    {
        entities.AddSystem({.name = "wrong", .writes = {IdOf<Position>()}, .reads = {IdOf<Velocity>()}, .update = std::move(update)});
        EXPECT_THROW(entities.Run(SystemStage::Fixed, 0.1f, pool), std::logic_error);
        entities.RemoveSystem("wrong");
    };
    fails([](const ChunkView &chunk) { static_cast<void>(chunk.Write<Velocity>()); });
    fails([](const ChunkView &chunk) { static_cast<void>(chunk.Read<Scale>()); });
    fails([&](const ChunkView &) { entities.Create({}); });
    fails([&](const ChunkView &) { entities.Destroy(entity); });
    fails([&](const ChunkView &) { entities.Clear(); });
    // Its commands are dropped with it, and the store goes on
    fails([](const ChunkView &chunk)
    {
        chunk.Commands().Destroy(chunk.Handles()[0]);
        throw std::logic_error("on purpose");
    });
    EXPECT_TRUE(entities.IsAlive(entity));
    EXPECT_EQ(entities.Count(), 1u);
    AddBuiltInSystems(entities);
    entities.Run(SystemStage::Fixed, 0.1f, pool);
}

TEST(EntitySystemTest, CommandsRunAfterTheSystemAndSkipWhatIsGone)
{
    Entities entities;
    std::vector<Entity> all;
    entities.Create(EntityTemplate().With<Position>(), 3, &all);
    entities.AddSystem({.name = "commands",
                        .reads = {IdOf<Position>()},
                        .update =
                            [&](const ChunkView &chunk)
                        {
                            EntityCommands &commands = chunk.Commands();
                            commands.Destroy(all[0]);
                            commands.Destroy(all[0]);
                            commands.Set(all[0], Lifetime{1});
                            commands.Set(all[1], Lifetime{2});
                            commands.Set(all[1], Lifetime{3});
                            commands.Remove<Position>(all[2]);
                            commands.Create(EntityTemplate().With<Scale>({5, 5, 5}), 4);
                            EXPECT_EQ(entities.Count(), 3u);
                        }});
    WorkerPool pool(1);
    entities.Run(SystemStage::Fixed, 0.1f, pool);
    EXPECT_FALSE(entities.IsAlive(all[0]));
    EXPECT_EQ(entities.Get<Lifetime>(all[1])->seconds, 3.0f);
    EXPECT_FALSE(entities.Has<Position>(all[2]));
    EXPECT_EQ(entities.Count(), 6u);
}

TEST(EntitySystemTest, BuiltInSystemsMoveAndExpire)
{
    Entities entities;
    AddBuiltInSystems(entities);
    const Entity entity = entities.Create(EntityTemplate().With<Position>({1, 0, 0}).With<Velocity>({2, 4, -8}).With<Lifetime>({0.75f}));
    const Entity forever = entities.Create(EntityTemplate().With<Position>());
    WorkerPool none(0);
    entities.Run(SystemStage::Fixed, 0.25f, none);
    entities.Run(SystemStage::Fixed, 0.25f, none);
    ASSERT_TRUE(entities.IsAlive(entity));
    EXPECT_EQ(entities.Get<Position>(entity)->x, 2.0f);
    EXPECT_EQ(entities.Get<Position>(entity)->y, 2.0f);
    EXPECT_EQ(entities.Get<Position>(entity)->z, -4.0f);
    entities.Run(SystemStage::Fixed, 0.25f, none);
    EXPECT_FALSE(entities.IsAlive(entity));
    EXPECT_TRUE(entities.IsAlive(forever));
}

TEST(EntitySystemTest, OptionalColumnsAreWrittenWhereTheyAre)
{
    Entities entities;
    const Entity with = entities.Create(EntityTemplate().With<Position>().With<Velocity>({1, 0, 0}));
    const Entity without = entities.Create(EntityTemplate().With<Position>());
    WorkerPool none(0);
    entities.AddSystem({.name = "optional",
                        .reads = {IdOf<Position>()},
                        .optional = {IdOf<Velocity>()},
                        .update = [](const ChunkView &chunk)
                        {
                            for (Velocity &velocity : chunk.TryWrite<Velocity>())
                            {
                                velocity.x += 1.0f;
                            }
                            EXPECT_THROW(static_cast<void>(chunk.TryWrite<Position>()), std::logic_error) << "only read";
                            EXPECT_TRUE(chunk.TryWrite<Tint>().empty()) << "not named";
                        }});
    entities.Run(SystemStage::Fixed, 0.1f, none);
    EXPECT_EQ(entities.Get<Velocity>(with)->x, 2.0f);
    EXPECT_FALSE(entities.Has<Velocity>(without));
    EXPECT_THROW(entities.AddSystem({.name = "twice", .reads = {IdOf<Position>()}, .optional = {IdOf<Position>()},
                                     .update = [](const ChunkView &) {}}), std::invalid_argument);
}

namespace
{
    void ExpectAt(const Entities &entities, const Entity entity, const float x, const float y, const float z)
    {
        const Position *const at = entities.Get<Position>(entity);
        ASSERT_NE(at, nullptr);
        EXPECT_NEAR(at->x, x, 1e-4f);
        EXPECT_NEAR(at->y, y, 1e-4f);
        EXPECT_NEAR(at->z, z, 1e-4f);
    }

    /// A quarter turn about z: x becomes y
    constexpr Rotation kQuarter{0.0f, 0.0f, 0.70710678f, 0.70710678f};
}

TEST(EntityParentTest, FollowsTheParentsPlaceTurnAndSize)
{
    Entities entities;
    AddBuiltInSystems(entities);
    WorkerPool none(0);
    // Made before their parents' values are final, and without a place of their own
    const Entity root = entities.Create(
        EntityTemplate().With<Position>({10, 0, 0}).With(kQuarter).With<Scale>({2, 1, 1}).With<Velocity>({1, 0, 0}));
    const Entity child = entities.Create(EntityTemplate().With<Parent>({.entity = root, .position = {3, 1, 0}, .rotation = kQuarter}));
    const Entity grandchild = entities.Create(EntityTemplate().With<Parent>({.entity = child, .position = {1, 0, 0}, .scale = {1, 5, 1}}));
    entities.Run(SystemStage::Fixed, 1.0f, none);
    // (3, 1) sized is (6, 1), turned (-1, 6), from the root after its move at (11, 0)
    ExpectAt(entities, child, 10, 6, 0);
    // Right of the child is, for the root, up: not sized by its x. Turned that is to the left.
    ExpectAt(entities, grandchild, 9, 6, 0);
    EXPECT_NEAR(entities.Get<Rotation>(grandchild)->z, 1.0f, 1e-4f) << "half a turn";
    EXPECT_EQ(entities.Get<Scale>(grandchild)->x, 2.0f);
    EXPECT_EQ(entities.Get<Scale>(grandchild)->y, 5.0f);

    entities.Get<Position>(child)->x = 1000; // not its place to say
    entities.Get<Parent>(child)->entity = {}; // in the world now
    entities.Run(SystemStage::Fixed, 1.0f, none);
    ExpectAt(entities, child, 3, 1, 0);
    ExpectAt(entities, grandchild, 3, 2, 0);
}

TEST(EntityParentTest, VelocityMovesItRelativeToTheParent)
{
    Entities entities;
    AddBuiltInSystems(entities);
    WorkerPool none(0);
    const Entity root = entities.Create(EntityTemplate().With<Position>({1, 0, 0}).With(kQuarter));
    const Entity child = entities.Create(EntityTemplate().With<Parent>({.entity = root}).With<Velocity>({4, 0, 0}));
    entities.Run(SystemStage::Fixed, 0.5f, none);
    entities.Run(SystemStage::Fixed, 0.5f, none);
    ExpectAt(entities, child, 1, 4, 0);
    EXPECT_NEAR(entities.Get<Parent>(child)->position.x, 4.0f, 1e-4f);
}

TEST(EntityParentTest, GoesWithItsParentInTheSameTick)
{
    Entities entities;
    AddBuiltInSystems(entities);
    WorkerPool none(0);
    const Entity root = entities.Create(EntityTemplate().With<Position>().With<Lifetime>({0.5f}));
    const Entity child = entities.Create(EntityTemplate().With<Parent>({.entity = root}));
    const Entity grandchild = entities.Create(EntityTemplate().With<Parent>({.entity = child}));
    const Entity other = entities.Create(EntityTemplate().With<Position>());
    entities.Run(SystemStage::Fixed, 0.25f, none);
    EXPECT_EQ(entities.Count(), 4u);
    entities.Run(SystemStage::Fixed, 0.25f, none);
    EXPECT_FALSE(entities.IsAlive(root));
    EXPECT_FALSE(entities.IsAlive(child));
    EXPECT_FALSE(entities.IsAlive(grandchild));
    EXPECT_TRUE(entities.IsAlive(other));
}

TEST(EntityParentTest, CirclesAndEndlessChainsAreDestroyed)
{
    Entities entities;
    AddBuiltInSystems(entities);
    WorkerPool none(0);
    const Entity a = entities.Create(EntityTemplate().With<Parent>());
    const Entity b = entities.Create(EntityTemplate().With<Parent>({.entity = a}));
    entities.Get<Parent>(a)->entity = b;
    entities.Run(SystemStage::Fixed, 0.1f, none);
    EXPECT_EQ(entities.Count(), 0u);

    std::vector chain{entities.Create(EntityTemplate().With<Position>({0, 7, 0}))};
    for (std::size_t i = 0; i < Parent::kMaxDepth + 1; ++i)
    {
        chain.push_back(entities.Create(EntityTemplate().With<Parent>({.entity = chain.back(), .position = {1, 0, 0}})));
    }
    entities.Run(SystemStage::Fixed, 0.1f, none);
    EXPECT_FALSE(entities.IsAlive(chain.back())) << "one ancestor too many";
    ASSERT_TRUE(entities.IsAlive(chain[Parent::kMaxDepth]));
    ExpectAt(entities, chain[Parent::kMaxDepth], static_cast<float>(Parent::kMaxDepth), 7, 0);
}

TEST(EntityParentTest, PlacedAtOnceOutsideATick)
{
    Entities entities;
    const Entity root = entities.Create(EntityTemplate().With<Position>({5, 0, 0}).With(kQuarter));
    EntityTemplate with = EntityTemplate().With<Parent>({.entity = root, .position = {2, 0, 0}});
    ASSERT_EQ(Place(with, entities), AttachProblem::None);
    const Entity child = entities.Create(with);
    ExpectAt(entities, child, 5, 2, 0);

    const Entity late = entities.Create({});
    ASSERT_EQ(Attach(entities, late, {.entity = child, .position = {1, 0, 0}}), AttachProblem::None);
    ExpectAt(entities, late, 5, 3, 0);
    // Its own Parent, from the store
    ASSERT_EQ(Attach(entities, late, *entities.Get<Parent>(late)), AttachProblem::None);
    ExpectAt(entities, late, 5, 3, 0);

    EXPECT_EQ(Attach(entities, root, {.entity = late}), AttachProblem::TooDeep) << "a circle";
    EXPECT_EQ(Attach(entities, late, {.entity = late}), AttachProblem::TooDeep);
    EXPECT_FALSE(entities.Has<Parent>(root));
    ExpectAt(entities, root, 5, 0, 0);
    entities.Destroy(root);
    EXPECT_EQ(Attach(entities, late, {.entity = child}), AttachProblem::ParentGone);
    EXPECT_EQ(Place(with, entities), AttachProblem::ParentGone);
    ExpectAt(entities, late, 5, 3, 0);
}

TEST(EntityParentTest, AnyNumberOfWorkersGivesTheSamePlaces)
{
    const auto simulate = [](const unsigned workers)
    {
        WorkerPool pool(workers, std::chrono::nanoseconds(0)); // shares out every loop
        Entities entities;
        AddBuiltInSystems(entities);
        std::minstd_rand random(5);
        std::vector<Entity> all;
        for (int i = 0; i < 6000; ++i)
        {
            const auto f = [&random] { return static_cast<float>(random() % 100) * 0.013f; };
            EntityTemplate with;
            with.With<Velocity>({f(), f(), f()});
            if (i < 200)
            {
                with.With<Position>({f(), f(), f()}).With<Lifetime>({f()}).With(kQuarter);
            }
            else
            {
                with.With<Parent>({.entity = all[random() % all.size()], .position = {f(), f(), f()}, .rotation = kQuarter,
                                   .scale = {1, 1.01f, 1}});
            }
            all.push_back(entities.Create(with));
        }
        for (int tick = 0; tick < 8; ++tick)
        {
            entities.Run(SystemStage::Fixed, 0.1f, pool);
        }
        std::vector<Position> places;
        for (const Entity entity : all)
        {
            const Position *const at = entities.Get<Position>(entity);
            places.push_back(at != nullptr ? *at : Position{-1, -1, -1});
        }
        return std::pair(entities.Count(), places);
    };
    const auto expected = simulate(0);
    EXPECT_GT(expected.first, 100u);
    EXPECT_LT(expected.first, 5900u) << "some went with their parents";
    for (const unsigned workers : {1u, 3u, 7u})
    {
        const auto got = simulate(workers);
        ASSERT_EQ(got.first, expected.first);
        ASSERT_EQ(std::memcmp(got.second.data(), expected.second.data(), expected.second.size() * sizeof(Position)), 0);
    }
}

// The guarantee the rest builds on: entities, their order, their handles and every value are the same with any number of
// workers, with systems that move, spawn, kill and change what entities have
TEST(EntitySystemTest, AnyNumberOfWorkersGivesTheSameStore)
{
    const auto simulate = [](const unsigned workers)
    {
        WorkerPool pool(workers, std::chrono::nanoseconds(0)); // shares out every loop
        Entities entities;
        AddBuiltInSystems(entities);
        for (int i = 0; i < 6000; ++i)
        {
            const float f = static_cast<float>(i);
            EntityTemplate with;
            with.With<Position>({f, 0, 0}).With<Velocity>({f * 0.37f, 1, 0});
            if (i % 3 == 0)
            {
                with.With<Lifetime>({0.1f + static_cast<float>(i % 40) * 0.05f});
            }
            entities.Create(with);
        }
        entities.AddSystem({.name = "split",
                            .writes = {IdOf<Velocity>()},
                            .reads = {IdOf<Position>()},
                            .update =
                                [](const ChunkView &chunk)
                            {
                                const auto velocities = chunk.Write<Velocity>();
                                const auto positions = chunk.Read<Position>();
                                for (std::size_t i = 0; i < chunk.Count(); ++i)
                                {
                                    velocities[i].x = velocities[i].x * 0.99f - positions[i].x * 0.01f;
                                    const Entity entity = chunk.Handles()[i];
                                    if (entity.slot % 97 == 0)
                                    {
                                        chunk.Commands().Create(EntityTemplate().With(positions[i]).With(velocities[i]).With<Lifetime>({0.3f}));
                                    }
                                    else if (entity.slot % 89 == 0)
                                    {
                                        chunk.Commands().Remove<Velocity>(entity);
                                    }
                                    else if (entity.slot % 83 == 0)
                                    {
                                        chunk.Commands().Set(entity, Lifetime{0.2f});
                                    }
                                }
                            }});
        for (int tick = 0; tick < 60; ++tick)
        {
            entities.Run(SystemStage::Fixed, 1.0f / 60.0f, pool);
        }
        return Positions(entities);
    };
    const auto alone = simulate(0);
    ASSERT_GT(alone.size(), 1000u);
    EXPECT_NE(alone.size(), 6000u);
    for (const unsigned workers : {1u, 3u, 8u})
    {
        EXPECT_EQ(simulate(workers), alone) << workers << " workers";
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Groups, views without a system, and errors that stay with their system

TEST(EntityGroupTest, AGroupIsCountedClearedAndFreedAlone)
{
    Entities entities;
    const Entity loose = entities.Create(EntityTemplate().With<Position>({1, 0, 0}));
    EntityGroup birds;
    EntityGroup fish;
    birds.MoveTo(entities);
    fish.MoveTo(entities);
    EXPECT_NE(birds.Number(), fish.Number());
    std::vector<Entity> made;
    entities.Create(EntityTemplate().With<Position>({2, 0, 0}), 3000, &made, birds.Number());
    entities.Create(EntityTemplate().With<Position>({3, 0, 0}), 5, nullptr, fish.Number());
    EXPECT_EQ(birds.Count(), 3000u);
    EXPECT_EQ(fish.Count(), 5u);
    EXPECT_EQ(entities.CountIn(Entities::kNoGroup), 1u);
    EXPECT_EQ(entities.GroupOf(made[7]), birds.Number());
    EXPECT_EQ(entities.GroupOf(loose), Entities::kNoGroup);

    // An entity keeps its group when its components change
    entities.Set<Velocity>(made[7], {1, 2, 3});
    EXPECT_EQ(entities.GroupOf(made[7]), birds.Number());
    EXPECT_EQ(birds.Count(), 3000u);
    entities.Remove<Velocity>(made[7]);
    EXPECT_EQ(entities.GroupOf(made[7]), birds.Number());

    const std::uint32_t number = birds.Number();
    entities.ClearGroup(number);
    EXPECT_EQ(birds.Count(), 0u);
    EXPECT_EQ(entities.Count(), 6u);
    EXPECT_FALSE(entities.IsAlive(made[7]));
    EXPECT_TRUE(entities.IsAlive(loose));

    entities.Create(EntityTemplate().With<Position>(), 2, nullptr, number);
    birds.Reset();
    EXPECT_EQ(entities.Count(), 6u);
    EXPECT_THROW(entities.Create(EntityTemplate().With<Position>(), 1, nullptr, number), std::invalid_argument);
    // The number is free again, and starts empty
    EntityGroup next;
    next.MoveTo(entities);
    EXPECT_EQ(next.Number(), number);
    EXPECT_EQ(next.Count(), 0u);
}

TEST(EntityGroupTest, AGroupOutlivesItsStore)
{
    EntityGroup group;
    {
        Entities entities;
        group.MoveTo(entities);
        entities.Create(EntityTemplate().With<Position>(), 4, nullptr, group.Number());
        EXPECT_EQ(group.Store(), &entities);
    }
    EXPECT_EQ(group.Store(), nullptr);
    EXPECT_EQ(group.Count(), 0u);
    group.Reset();

    Entities other;
    group.MoveTo(other);
    EXPECT_EQ(group.Store(), &other);
}

TEST(EntityGroupTest, WhatASystemMakesIsInTheGroupOfItsChunk)
{
    Entities entities;
    EntityGroup group;
    group.MoveTo(entities);
    entities.Create(EntityTemplate().With<Position>(), 10);
    entities.Create(EntityTemplate().With<Position>(), 3, nullptr, group.Number());
    entities.AddSystem({.name = "EntityGroupTest.Double",
                        .reads = {IdOf<Position>()},
                        .update = [](const ChunkView &chunk)
                        { chunk.Commands().Create(EntityTemplate().With<Scale>(), chunk.Count()); }});
    WorkerPool pool(3, std::chrono::nanoseconds(0));
    entities.Run(SystemStage::Fixed, 0.1f, pool);
    EXPECT_EQ(group.Count(), 6u);
    EXPECT_EQ(entities.CountIn(Entities::kNoGroup), 20u);
}

TEST(EntitiesTest, ChunksShowWhatIsThereWithoutASystem)
{
    Entities entities;
    EntityGroup group;
    group.MoveTo(entities);
    entities.Create(EntityTemplate().With<Position>({1, 0, 0}), 2000);
    entities.Create(EntityTemplate().With<Position>({2, 0, 0}).With<Scale>({5, 5, 5}), 7, nullptr, group.Number());
    entities.Create(EntityTemplate().With<Scale>(), 9);

    const std::vector reads{IdOf<Position>()};
    const std::vector optional{IdOf<Scale>()};
    const auto sum = [&](const std::optional<std::uint32_t> in)
    {
        std::size_t count = 0;
        std::size_t scaled = 0;
        for (const ChunkView &chunk : entities.Chunks(reads, optional, in))
        {
            EXPECT_EQ(chunk.Read<Position>().size(), chunk.Count());
            EXPECT_THROW(static_cast<void>(chunk.Write<Position>()), std::logic_error);
            const auto scales = chunk.TryRead<Scale>();
            EXPECT_TRUE(scales.empty() || scales[0].x == 5.0f);
            EXPECT_TRUE(chunk.TryRead<Velocity>().empty());
            count += chunk.Count();
            scaled += scales.size();
        }
        return std::pair(count, scaled);
    };
    EXPECT_EQ(sum(std::nullopt), std::pair(std::size_t{2007}, std::size_t{7}));
    EXPECT_EQ(sum(group.Number()), std::pair(std::size_t{7}, std::size_t{7}));
    EXPECT_EQ(sum(Entities::kNoGroup), std::pair(std::size_t{2000}, std::size_t{0}));

    EXPECT_EQ(entities.CountWith({}), 2016u);
    EXPECT_EQ(entities.CountWith(reads), 2007u);
    EXPECT_EQ(entities.CountWith(optional), 16u);
}

TEST(EntitySystemTest, AnErrorASystemHandlesStaysWithIt)
{
    Entities entities;
    entities.Create(EntityTemplate().With<Position>(), 5000);
    std::vector<std::string> errors;
    int after = 0;
    entities.AddSystem({.name = "EntitySystemTest.Fails",
                        .reads = {IdOf<Position>()},
                        .update =
                            [](const ChunkView &chunk)
                        {
                            chunk.Commands().Create(EntityTemplate().With<Position>());
                            throw std::runtime_error("it broke");
                        },
                        .onError = [&errors](const std::string &why) { errors.push_back(why); }});
    entities.AddSystem({.name = "EntitySystemTest.After",
                        .order = 1,
                        .reads = {IdOf<Position>()},
                        .update = [&after](const ChunkView &) { ++after; },
                        .serial = true});
    WorkerPool pool(3, std::chrono::nanoseconds(0));
    entities.Run(SystemStage::Fixed, 0.1f, pool);
    EXPECT_EQ(errors, std::vector<std::string>{"it broke"}) << "once for the system, not for each chunk";
    EXPECT_GT(after, 0) << "the later systems still run";
    EXPECT_EQ(entities.Count(), 5000u) << "what it asked for is dropped";
    entities.Create(EntityTemplate().With<Position>()); // the store can be changed again
}

TEST(EntityTypesTest, ARedefinedTypeKeepsItsIdUnlessItsFieldsChange)
{
    ComponentDesc desc = Plain("EntityTypesTest.Changing");
    const ComponentId first = ComponentTypes::Redefine(desc);
    EXPECT_EQ(ComponentTypes::Find("EntityTypesTest.Changing"), first);
    const ComponentDesc &held = ComponentTypes::Get(first);

    desc.defaults.assign(desc.size, std::byte{0});
    desc.defaults[0] = std::byte{7};
    EXPECT_EQ(ComponentTypes::Redefine(desc), first);
    EXPECT_EQ(held.defaults, desc.defaults);

    desc.fields[0].name = "renamed";
    const ComponentId second = ComponentTypes::Redefine(desc);
    EXPECT_NE(second, first);
    EXPECT_EQ(ComponentTypes::Find("EntityTypesTest.Changing"), second);
    EXPECT_NE(held.fields[0].name, "renamed");
}

TEST(EntityTypesTest, FieldsGoToNumbersAndBack)
{
    std::array<double, 4> numbers{};
    const auto back = [&numbers]<typename T>(const FieldKind kind, const T &value)
    {
        T other{};
        LoadField(kind, &value, numbers);
        EXPECT_TRUE(StoreField(kind, &other, numbers));
        EXPECT_EQ(std::memcmp(&value, &other, sizeof(T)), 0);
    };
    back(FieldKind::Bool, true);
    back(FieldKind::Int, std::int32_t{-2147483647});
    back(FieldKind::Float, 0.1f);
    back(FieldKind::Vector2, std::array{1.0f, 2.0f});
    back(FieldKind::Vector3, std::array{1.0f, 2.0f, 3.0f});
    back(FieldKind::Quaternion, std::array{1.0f, 2.0f, 3.0f, 4.0f});
    back(FieldKind::Color, std::array{1.0f, 0.5f, 0.25f, 0.0f});
    EXPECT_EQ(FieldNumbers(FieldKind::Vector3), 3u);
    EXPECT_EQ(FieldNumbers(FieldKind::Entity), 0u);
    EXPECT_EQ(FieldNumbers(FieldKind::Asset), 0u);
    EXPECT_EQ(FieldSize(FieldKind::Asset), 16u);

    std::int32_t whole = 0;
    EXPECT_TRUE(StoreField(FieldKind::Int, &whole, std::array{-2.9, 0.0, 0.0, 0.0}));
    EXPECT_EQ(whole, -2);
    EXPECT_TRUE(StoreField(FieldKind::Int, &whole, std::array{1e20, 0.0, 0.0, 0.0}));
    EXPECT_EQ(whole, 2147483647);
    float real = 5.0f;
    for (const double bad : {std::nan(""), HUGE_VAL, 1e39})
    {
        EXPECT_FALSE(StoreField(FieldKind::Float, &real, std::array{bad, 0.0, 0.0, 0.0}));
        EXPECT_FALSE(StoreField(FieldKind::Int, &whole, std::array{bad, 0.0, 0.0, 0.0}));
    }
    EXPECT_EQ(real, 5.0f);
}

TEST(EntitiesTest, SetsAreTheComponentsThatEntitiesHaveTogether)
{
    Entities store;
    EXPECT_TRUE(store.Sets().empty());
    const EntityTemplate still = EntityTemplate().With<Position>();
    const EntityTemplate moving = EntityTemplate().With<Position>().With<Velocity>();
    store.Create(still, 2);
    const Entity one = store.Create(moving);
    const std::uint32_t group = store.NewGroup();
    store.Create(moving, 4, nullptr, group);
    const Entity gone = store.Create(EntityTemplate().With<Scale>());
    store.Destroy(gone);

    const auto sets = store.Sets();
    ASSERT_EQ(sets.size(), 2u) << "an emptied set is none, and the groups are counted together";
    EXPECT_EQ(sets[0].count, 5u);
    EXPECT_EQ(sets[0].types, store.TypesOf(one));
    EXPECT_EQ(sets[0].types.size(), 2u);
    EXPECT_EQ(sets[1].count, 2u);
    EXPECT_EQ(sets[1].types, std::vector{IdOf<Position>()});
    EXPECT_TRUE(store.TypesOf(gone).empty());
}

TEST(EntityTypesTest, LayOutPutsFieldsWhereNoneIsMisaligned)
{
    const ComponentDesc desc = LayOut("EntitiesTest.LaidOut", {{"on", FieldKind::Bool},
                                                               {"turn", FieldKind::Quaternion},
                                                               {"big", FieldKind::Float},
                                                               {"also", FieldKind::Bool}});
    std::vector<std::string> names;
    for (const FieldDesc &field : desc.fields)
    {
        names.push_back(field.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"big", "turn", "also", "on"}));
    EXPECT_EQ(desc.size, 24u);
    EXPECT_EQ(desc.alignment, 4u);
    float w = 0.0f;
    std::memcpy(&w, desc.defaults.data() + desc.fields[1].offset + 12, sizeof(w));
    EXPECT_EQ(w, 1.0f) << "no turn, rather than no rotation at all";
    const ComponentId id = ComponentTypes::Register(desc);
    EXPECT_EQ(std::ranges::count(ComponentTypes::All(), id), 1);

    const ComponentDesc empty = LayOut("EntitiesTest.Nothing", {});
    EXPECT_EQ(empty.size, 1u) << "a mark still has a size";
}

TEST(EntityTypesTest, EveryKindHasANameThatFindsIt)
{
    for (int i = 0; i <= static_cast<int>(FieldKind::Asset); ++i)
    {
        const auto kind = static_cast<FieldKind>(i);
        EXPECT_FALSE(FieldKindName(kind).empty()) << i;
        EXPECT_EQ(FieldKindCalled(FieldKindName(kind)), kind) << i;
    }
    EXPECT_FALSE(FieldKindCalled("Float").has_value());
}

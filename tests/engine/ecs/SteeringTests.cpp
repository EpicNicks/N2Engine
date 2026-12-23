// Issue #563: entities that steer past each other, and questions about who is where (docs/entities.html#steering, #queries)

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/ecs/Steering.hpp"
#include "engine/jobs/WorkerPool.hpp"

using namespace N2Engine::ECS;
using N2Engine::Jobs::WorkerPool;

namespace
{
    constexpr float kTick = 1.0f / 60.0f;

    struct Town
    {
        explicit Town(const unsigned workers = 0, SteerGuests guests = nullptr) : pool(workers)
        {
            AddBuiltInSystems(store, std::move(guests));
        }

        Entity Walker(const Position &from, const SteerPoint &to, const Steering &steering = {})
        {
            return store.Create(EntityTemplate().With(from).With<Velocity>().With<Body>().With(steering).With(Seek{.target = to}));
        }
        void Run(const int ticks = 1)
        {
            for (int i = 0; i < ticks; ++i)
            {
                store.Run(SystemStage::Fixed, kTick, pool);
            }
        }
        [[nodiscard]] const Position &At(const Entity entity) const { return *store.Get<Position>(entity); }

        Entities store;
        WorkerPool pool;
    };

    float Between(const Position &a, const Position &b)
    {
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
    }

    /// The smallest gap between two balls of radius 0.5; below 0 when they overlap
    float SmallestGap(const Town &town, const std::vector<Entity> &all)
    {
        float least = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            for (std::size_t j = 0; j < i; ++j)
            {
                least = std::min(least, Between(town.At(all[i]), town.At(all[j])) - 1.0f);
            }
        }
        return least;
    }
}

TEST(SteeringTest, OneAloneGoesToItsTargetAndStands)
{
    Town town;
    const Entity one = town.store.Create(EntityTemplate()
                                             .With<Position>({0, 3, 0})
                                             .With(Velocity{0, -1, 0})
                                             .With<Rotation>()
                                             .With(Steering{.speed = 2, .turnSpeed = 360})
                                             .With(Seek{.target = {4, 50, 0}}));
    town.Run(60);
    EXPECT_NEAR(town.At(one).x, 2.0f, 0.15f) << "at its speed, after it got up to it";
    EXPECT_NEAR(town.At(one).y, 2.0f, 1e-3f) << "what it does across the ground is left alone";
    const Rotation &turned = *town.store.Get<Rotation>(one);
    EXPECT_NEAR(turned.y, std::sqrt(0.5f), 1e-3f) << "+z in front, so a quarter turn about y";
    town.Run(300);
    EXPECT_NEAR(town.At(one).x, 4.0f, 0.11f);
    EXPECT_NEAR(town.store.Get<Velocity>(one)->x, 0.0f, 1e-3f);
}

TEST(SteeringTest, OneWithoutAVelocityGetsOne)
{
    Town town;
    const Entity one = town.store.Create(EntityTemplate().With<Position>().With(Steering{.turnSpeed = 90}).With(Seek{.target = {0, 0, -5}}));
    town.Run(200);
    EXPECT_NEAR(town.At(one).z, -5.0f, 0.11f);
    EXPECT_TRUE(town.store.Has<Rotation>(one));
}

TEST(SteeringTest, SeekFollowsAnEntityAndThenGoesToWhereItWasLast)
{
    Town town;
    const Entity prey = town.store.Create(EntityTemplate().With<Position>({5, 0, 0}).With(Velocity{0, 0, 1}));
    const Entity hunter = town.store.Create(
        EntityTemplate().With<Position>().With<Velocity>().With<Steering>().With(Seek{.target = {-90, 0, 0}, .entity = prey}));
    town.Run(60);
    EXPECT_GT(town.At(hunter).x, 1.0f);
    const Position last = town.At(prey);
    town.store.Destroy(prey);
    town.Run(400);
    EXPECT_LT(Between(town.At(hunter), last), 0.13f);
}

TEST(SteeringTest, FleeKeepsItsDistance)
{
    Town town;
    const Entity wolf = town.store.Create(EntityTemplate().With<Position>());
    const Entity sheep = town.store.Create(
        EntityTemplate().With<Position>({1, 0, 1}).With<Velocity>().With<Steering>().With(Flee{.entity = wolf, .distance = 6}));
    town.Run(600);
    EXPECT_GT(Between(town.At(sheep), town.At(wolf)), 5.0f);
    EXPECT_LT(Between(town.At(sheep), town.At(wolf)), 6.5f) << "farther than that it does not mind";
}

// In a picture's plane and on the ground: around what stands, and past whom it meets head on
TEST(SteeringTest, TheyGoRoundWhatIsInTheWay)
{
    for (const bool picture : {false, true})
    {
        SCOPED_TRACE(picture ? "picture" : "ground");
        const auto place = [&](const float x, const float other) { return picture ? Position{x, other, 0} : Position{x, 0, other}; };
        const Steering steering{.plane = picture ? 1 : 0};
        Town town;
        const std::vector two{town.Walker(place(-6, 0), {6, 0, 0}, steering), town.Walker(place(6, 0), {-6, 0, 0}, steering)};
        const Entity column = town.store.Create(EntityTemplate().With(place(0, 20)).With(Body{2.0f}));
        const Entity third = town.Walker(place(-6, 20), picture ? SteerPoint{6, 20, 0} : SteerPoint{6, 0, 20}, steering);
        float least = 9.0f;
        float gap = 9.0f;
        for (int i = 0; i < 480; ++i)
        {
            town.Run();
            least = std::min(least, SmallestGap(town, two));
            gap = std::min(gap, Between(town.At(third), town.At(column)) - 2.5f);
        }
        EXPECT_GT(least, 0.0f);
        EXPECT_GT(gap, -0.01f);
        EXPECT_NEAR(town.At(two[0]).x, 6.0f, 0.11f);
        EXPECT_NEAR(town.At(two[1]).x, -6.0f, 0.11f);
        EXPECT_NEAR(town.At(third).x, 6.0f, 0.11f);
        EXPECT_EQ(town.At(column).x, 0.0f);
    }
}

// The hard case: all want through one point at once. A ring that closes there would stand for ever.
TEST(SteeringTest, ManyCrossACircleWithoutStandingInEachOther)
{
    for (const int count : {6, 12, 16, 40})
    {
        for (const float lookAhead : {0.5f, 1.0f, 3.0f})
        {
            SCOPED_TRACE(testing::Message() << count << " that look " << lookAhead << " s ahead");
            Town town;
            const float radius = std::max(4.0f, static_cast<float>(count) * 0.35f);
            std::vector<Entity> all;
            std::vector<Position> goals;
            for (int i = 0; i < count; ++i)
            {
                const float angle = 6.2831853f * static_cast<float>(i) / static_cast<float>(count);
                const Position from{radius * std::cos(angle), 0, radius * std::sin(angle)};
                goals.push_back({-from.x, 0, -from.z});
                all.push_back(town.Walker(from, {-from.x, 0, -from.z}, {.lookAhead = lookAhead}));
            }
            float least = 9.0f;
            for (int i = 0; i < 1800; ++i)
            {
                town.Run();
                least = std::min(least, SmallestGap(town, all));
            }
            EXPECT_GT(least, -0.1f);
            for (std::size_t i = 0; i < all.size(); ++i)
            {
                EXPECT_LT(Between(town.At(all[i]), goals[i]), 0.3f) << i;
            }
        }
    }
}

TEST(SteeringTest, ThoseThatStandMakeRoomAndGuestsAreGoneRound)
{
    const auto guests = std::make_shared<std::vector<SteerNeighbour>>();
    Town town(0, guests);
    std::vector<Entity> all;
    for (int i = 0; i < 9; ++i)
    {
        all.push_back(town.store.Create(EntityTemplate()
                                            .With<Position>({static_cast<float>(i % 3) * 0.6f, 0, static_cast<float>(i / 3) * 0.6f})
                                            .With<Velocity>()
                                            .With<Body>()
                                            .With<Steering>()));
    }
    town.Run(300);
    EXPECT_GT(SmallestGap(town, all), 0.0f);

    const Entity walker = town.Walker({40, 0, 0}, {52, 0, 0});
    guests->push_back({.position = {46, 0, 0}, .radius = 1.0f});
    float gap = 9.0f;
    for (int i = 0; i < 400; ++i)
    {
        town.Run();
        gap = std::min(gap, Between(town.At(walker), {46, 0, 0}) - 1.5f);
    }
    EXPECT_GT(gap, -0.01f);
    EXPECT_NEAR(town.At(walker).x, 52.0f, 0.11f);
}

TEST(SteeringTest, WhoIsAboveIsNotInTheWayAndInSpaceTheyKeepApart)
{
    Town town;
    const Entity walker = town.Walker({-4, 0, 0}, {4, 0, 0});
    town.store.Create(EntityTemplate().With<Position>({0, 3, 0}).With(Body{1.0f}));
    float aside = 0.0f;
    for (int i = 0; i < 240; ++i)
    {
        town.Run();
        aside = std::max(aside, std::fabs(town.At(walker).z));
    }
    EXPECT_EQ(aside, 0.0f);

    const std::vector fish{town.Walker({0, 50, 0}, {0, 60, 0}, {.plane = 2}), town.Walker({0, 50.4f, 0.1f}, {0, 60, 0}, {.plane = 2})};
    town.Run(400);
    EXPECT_GT(town.At(fish[0]).y, 58.0f) << "up as well";
    EXPECT_GT(SmallestGap(town, fish), -0.1f);
}

TEST(SteeringTest, AnyNumberOfWorkersGivesTheSameWays)
{
    const auto run = [](const unsigned workers)
    {
        Town town(workers);
        for (int i = 0; i < 1500; ++i)
        {
            town.Walker({static_cast<float>(i % 40) * 1.3f, 0, static_cast<float>(i / 40) * 1.3f}, {25, 0, 25});
        }
        town.Run(60);
        return town.store.HashSimulatedState(town.pool).value();
    };
    EXPECT_EQ(run(0), run(3));
}

TEST(SteeringTest, NonsenseInTheComponentsStaysFinite)
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInfinite = std::numeric_limits<float>::infinity();
    Town town;
    std::vector<Entity> all;
    for (const float bad : {kNan, kInfinite, -kInfinite, -1.0f, 0.0f, 1.0e30f})
    {
        all.push_back(town.store.Create(EntityTemplate()
                                            .With<Position>({static_cast<float>(all.size()) * 0.1f, 0, 0})
                                            .With<Velocity>()
                                            .With(Body{bad})
                                            .With(Steering{bad, bad, bad, bad, bad, 77})
                                            .With(Seek{.target = {1, 0, 1}, .slowingDistance = bad, .stoppingDistance = bad})
                                            .With(Flee{.from = {0, 0, 0}, .distance = bad})));
    }
    // At one place, and one that is nowhere
    town.Walker({0, 0, 0}, {5, 0, 0});
    town.Walker({0, 0, 0}, {5, 0, 0});
    town.store.Create(EntityTemplate().With(Position{kNan, 0, 0}).With<Body>());
    town.Run(30);
    for (const Entity entity : all)
    {
        const Position &at = town.At(entity);
        EXPECT_TRUE(std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z));
    }
}

// Against looking at every one
TEST(SteerFieldTest, NearestFindsTheNearest)
{
    std::uint32_t state = 7;
    const auto random = [&state](const float most)
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f * most;
    };
    for (const int count : {1, 5, 300})
    {
        SteerField field;
        std::vector<SteerNeighbour> all;
        for (int i = 0; i < count; ++i)
        {
            all.push_back({.position = {random(60) - 30, random(1), random(60) - 30},
                           .radius = i % 50 == 7 ? 6.0f : random(0.6f),
                           .entity = {static_cast<std::uint32_t>(i), 1}});
            field.Add(all.back());
        }
        field.Sort(SteerPlane::Ground, 3.0f);
        for (int i = 0; i < 300; ++i)
        {
            const SteerPoint point{random(80) - 40, 0, random(80) - 40};
            const float reach = random(20);
            const Entity but{static_cast<std::uint32_t>(i), 1};
            std::vector<std::pair<float, std::uint32_t>> expected;
            for (std::uint32_t n = 0; n < all.size(); ++n)
            {
                const float x = all[n].position.x - point.x;
                const float z = all[n].position.z - point.z;
                const float distance = std::sqrt(x * x + z * z) - all[n].radius;
                if (distance <= reach && all[n].entity != but)
                {
                    expected.emplace_back(distance, n);
                }
            }
            std::ranges::sort(expected);
            expected.resize(std::min(expected.size(), SteerField::kMost));
            std::array<std::uint32_t, SteerField::kMost> found{};
            const std::size_t got = field.Nearest(point, reach, found, but);
            ASSERT_EQ(got, expected.size());
            for (std::size_t n = 0; n < got; ++n)
            {
                ASSERT_EQ(found[n], expected[n].second) << count << ", question " << i;
            }
        }
    }
}

TEST(EntityQueryTest, NearGoesByTheEdge)
{
    Entities store;
    EXPECT_TRUE(Near(store, {}, 100.0f).empty());
    const Entity point = store.Create(EntityTemplate().With<Position>({3, 0, 0}));
    const Entity large = store.Create(EntityTemplate().With<Position>({0, 6, 0}).With(Body{4.0f}).With<Tint>());
    const Entity around = store.Create(EntityTemplate().With<Position>({0, 0, 1}).With(Body{2.0f}));
    store.Create(EntityTemplate().With<Position>({30, 0, 0}).With<Tint>());
    store.Create(EntityTemplate().With<Tint>());

    const auto all = Near(store, {}, 3.0f);
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].entity, around);
    EXPECT_FLOAT_EQ(all[0].distance, -1.0f);
    EXPECT_EQ(all[1].entity, large);
    EXPECT_FLOAT_EQ(all[1].distance, 2.0f);
    EXPECT_EQ(all[2].entity, point);
    EXPECT_EQ(Near(store, {}, 3.0f, {}, 1).size(), 1u);
    EXPECT_EQ(Near(store, {}, 2.5f).size(), 2u);
    const std::array tinted{IdOf<Tint>()};
    ASSERT_EQ(Near(store, {}, 3.0f, tinted).size(), 1u);
    EXPECT_EQ(Near(store, {}, 3.0f, tinted)[0].entity, large);
    const std::array asked{IdOf<Body>(), IdOf<Position>()};
    EXPECT_EQ(Near(store, {}, 3.0f, asked).size(), 2u) << "naming what it uses itself";
}

TEST(EntityQueryTest, ARayMeetsTheFirstBody)
{
    Entities store;
    const Entity self = store.Create(EntityTemplate().With<Position>().With<Body>());
    store.Create(EntityTemplate().With<Position>({3, 0, 0})); // no body
    const Entity first = store.Create(EntityTemplate().With<Position>({5, 0.5f, 0}).With(Body{1.0f}));
    const Entity second = store.Create(EntityTemplate().With<Position>({9, 0, 0}).With(Body{1.0f}).With<Tint>());
    store.Create(EntityTemplate().With<Position>({-4, 0, 0}).With<Body>());

    const auto hit = Raycast(store, {}, {10, 0, 0}, 100.0f);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit->entity, first);
    EXPECT_NEAR(hit->distance, 5.0f - std::sqrt(0.75f), 1e-5f);
    EXPECT_NEAR(hit->point.x, hit->distance, 1e-5f);
    const std::array tinted{IdOf<Tint>()};
    EXPECT_EQ(Raycast(store, {}, {1, 0, 0}, 100.0f, tinted)->entity, second);
    EXPECT_FALSE(Raycast(store, {}, {1, 0, 0}, 4.0f).has_value());
    EXPECT_FALSE(Raycast(store, {}, {0, 0, 0}, 100.0f).has_value());
    EXPECT_FALSE(Raycast(store, {}, {0, 1, 0}, 100.0f).has_value()) << "not the one it starts in";
    EXPECT_EQ(Raycast(store, {0, 5, 0}, {0, -1, 0}, 100.0f)->entity, self);
}

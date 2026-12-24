// Boxes and capsules for Near and Raycast (issue #603, docs/entities.html#body-shape)
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <random>

#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/ecs/Steering.hpp"

using namespace N2Engine;
using namespace N2Engine::ECS;

namespace
{
    constexpr BodyShape Box(const float x, const float y, const float z) { return {.halfExtents = {x, y, z}}; }
    constexpr BodyShape Capsule(const float radius, const float height)
    {
        return {.kind = static_cast<std::int32_t>(BodyShapeKind::Capsule), .radius = radius, .height = height};
    }
    /// Turned by so many degrees about y, and about z
    Rotation About(const float y, const float z = 0.0f)
    {
        const float a = y * 0.00872664626f;
        const float b = z * 0.00872664626f;
        return {std::sin(a) * std::sin(b), std::sin(a) * std::cos(b), std::cos(a) * std::sin(b), std::cos(a) * std::cos(b)};
    }

    float DistanceOf(const Entities &store, const Position &point)
    {
        const auto found = Near(store, point, 1000.0f);
        return found.size() == 1 ? found[0].distance : std::numeric_limits<float>::quiet_NaN();
    }
}

TEST(BodyShapeTest, ABoxIsAsFarAsItsNearestSide)
{
    Entities store;
    store.Create(EntityTemplate().With<Position>({10, 0, 0}).With(Box(4, 1, 2)).With<Body>({50.0f}));
    EXPECT_FLOAT_EQ(DistanceOf(store, {0, 0, 0}), 6.0f) << "not the ball of its Body";
    EXPECT_FLOAT_EQ(DistanceOf(store, {10, 3, 1}), 2.0f);
    EXPECT_FLOAT_EQ(DistanceOf(store, {17, 5, 0}), 5.0f) << "from an edge";
    EXPECT_FLOAT_EQ(DistanceOf(store, {10, 0.75f, 0}), -0.25f) << "inside";
    EXPECT_TRUE(Near(store, {0, 0, 0}, 5.9f).empty());
    EXPECT_EQ(Near(store, {0, 0, 0}, 6.0f).size(), 1u);
}

TEST(BodyShapeTest, ACapsuleIsRoundAtItsEnds)
{
    Entities store;
    const Entity one = store.Create(EntityTemplate().With<Position>().With(Capsule(1, 6)));
    EXPECT_FLOAT_EQ(DistanceOf(store, {4, 1.5f, 0}), 3.0f);
    EXPECT_FLOAT_EQ(DistanceOf(store, {0, 5, 0}), 2.0f);
    EXPECT_FLOAT_EQ(DistanceOf(store, {3, 6, 0}), 4.0f) << "from the middle of its round end";
    EXPECT_FLOAT_EQ(DistanceOf(store, {0.5f, 0, 0}), -0.5f);
    store.Set(one, Capsule(1, 0.5f));
    EXPECT_FLOAT_EQ(DistanceOf(store, {0, 4, 0}), 3.0f) << "lower than it is wide: a ball";
}

TEST(BodyShapeTest, ItTurnsWithTheEntityAndItsOffsetToo)
{
    Entities store;
    BodyShape wall = Box(4, 1, 0.5f);
    const Entity one = store.Create(EntityTemplate().With<Position>().With(wall).With(About(90)));
    EXPECT_NEAR(DistanceOf(store, {0, 0, 6}), 2.0f, 1e-5f) << "it is long in z now";
    EXPECT_NEAR(DistanceOf(store, {2, 0, 0}), 1.5f, 1e-5f);
    wall.offset = {4, 0, 0};
    store.Set(one, wall);
    EXPECT_NEAR(DistanceOf(store, {0, 0, -10}), 2.0f, 1e-5f) << "x of its own is -z";
    EXPECT_NEAR(DistanceOf(store, {0, 0, 2}), 2.0f, 1e-5f);
    // A rotation that is not of length 1 is the same one, and one of length 0 is none
    store.Set(one, Rotation{0, 3, 0, 3});
    EXPECT_NEAR(DistanceOf(store, {0, 0, -10}), 2.0f, 1e-5f);
    store.Set(one, Rotation{0, 0, 0, 0});
    EXPECT_FLOAT_EQ(DistanceOf(store, {10, 0, 0}), 2.0f);
}

TEST(BodyShapeTest, ARayMeetsTheSideItComesTo)
{
    Entities store;
    const Entity wall = store.Create(EntityTemplate().With<Position>({0, 0, 5}).With(Box(4, 1, 0.5f)));
    const auto at = [&](const Position &from, const Position &way) { return Raycast(store, from, way, 100.0f); };
    EXPECT_FLOAT_EQ(at({3.9f, 0, 0}, {0, 0, 2})->distance, 4.5f) << "a ball so long would be met sooner";
    EXPECT_FLOAT_EQ(at({3.9f, 0, 0}, {0, 0, 2})->point.z, 4.5f);
    EXPECT_FALSE(at({4.1f, 0, 0}, {0, 0, 1}).has_value());
    EXPECT_FALSE(at({0, 0, 0}, {0, 0, -1}).has_value()) << "it goes away";
    EXPECT_FALSE(at({0, 0, 5}, {0, 0, 1}).has_value()) << "it starts in it";
    EXPECT_FALSE(Raycast(store, {}, {0, 0, 1}, 4.4f).has_value()) << "too far";
    store.Set(wall, About(90));
    EXPECT_NEAR(at({0, 0, 0}, {0, 0, 1})->distance, 1.0f, 1e-5f);

    store.Set(wall, Rotation{});
    store.Set(wall, Capsule(1, 6));
    EXPECT_FLOAT_EQ(at({0, 1.9f, 0}, {0, 0, 1})->distance, 4.0f) << "the side";
    EXPECT_FLOAT_EQ(at({0, 2.6f, 0}, {0, 0, 1})->distance, 4.2f) << "a round end";
    EXPECT_FLOAT_EQ(at({0, 9, 5}, {0, -1, 0})->distance, 6.0f) << "along it";
    EXPECT_FALSE(at({0, 3.1f, 0}, {0, 0, 1}).has_value());
    EXPECT_FALSE(at({0, 0, 5}, {0, 0, 1}).has_value());

    // With balls about, the first one counts, whatever it is
    const Entity ball = store.Create(EntityTemplate().With<Position>({0, 0, 2}).With<Body>());
    EXPECT_EQ(at({}, {0, 0, 1})->entity, ball);
    EXPECT_EQ(at({1, 0, 0}, {0, 0, 1})->entity, wall);
}

TEST(BodyShapeTest, ARayAndADistanceAgree)
{
    // From anywhere, in any direction near it: the place that is met is on the edge, and nothing before it is inside
    std::mt19937 random(603);
    const auto number = [&](const float most) { return (static_cast<float>(random() % 20001) / 10000.0f - 1.0f) * most; };
    int met = 0;
    for (int i = 0; i < 4000; ++i)
    {
        Entities store;
        BodyShape shape = i % 2 == 0 ? Box(std::abs(number(3)), std::abs(number(3)), std::abs(number(3)))
                                     : Capsule(0.1f + std::abs(number(1)), std::abs(number(5)));
        shape.offset = {number(1), number(1), number(1)};
        const Position place{number(3), number(3), number(3)};
        store.Create(EntityTemplate().With(place).With(shape)
                         .With(Rotation{number(1), number(1), number(1), 1.1f + number(1)}));
        const Position from{number(8), number(8), number(8)};
        const Position way{place.x + number(3) - from.x, place.y + number(3) - from.y, place.z + number(3) - from.z};
        const float start = DistanceOf(store, from);
        const auto hit = Raycast(store, from, way, 100.0f);
        const float length = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
        const float until = hit ? hit->distance : 30.0f;
        if (hit)
        {
            ++met;
            EXPECT_GT(start, 0.0f) << i;
            EXPECT_NEAR(DistanceOf(store, hit->point), 0.0f, 2e-4f) << i;
        }
        if (start > 0.0f && length > 0.0f)
        {
            for (int part = 0; part < 20; ++part)
            {
                const float far = until * static_cast<float>(part) / 20.0f / length;
                EXPECT_GT(DistanceOf(store, {from.x + way.x * far, from.y + way.y * far, from.z + way.z * far}), -2e-4f) << i;
            }
        }
    }
    EXPECT_GT(met, 500);
}

TEST(BodyShapeTest, WhatIsNoShapeOrPlaceIsNotFound)
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    for (const Position &place : {Position{kNan, 0, 0}, Position{0, kNan, 0}, Position{0, 0, kNan}})
    {
        Entities store;
        store.Create(EntityTemplate().With(place).With(Box(1, 1, 1)));
        store.Create(EntityTemplate().With(place).With(Capsule(1, 3)));
        EXPECT_TRUE(Near(store, {}, 100.0f).empty());
        EXPECT_FALSE(Raycast(store, {0, 0, -5}, {0, 0, 1}, 100.0f).has_value());
    }
    // Sizes that are none count as 0: a point
    Entities store;
    store.Create(EntityTemplate().With<Position>().With(Box(-1, kNan, 0)));
    EXPECT_FLOAT_EQ(DistanceOf(store, {0, 3, 4}), 5.0f);
    // A box without thickness is met from both sides
    Entities flat;
    flat.Create(EntityTemplate().With<Position>().With(Box(1, 1, 0)));
    EXPECT_FLOAT_EQ(Raycast(flat, {0, 0, -5}, {0, 0, 1}, 100.0f)->distance, 5.0f);
    EXPECT_FLOAT_EQ(Raycast(flat, {0, 0, 5}, {0, 0, -1}, 100.0f)->distance, 5.0f);
}

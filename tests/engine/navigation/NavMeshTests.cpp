// Issue #563: baking the ground an agent can walk on, its file, and what it answers (docs/navigation.html).

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "engine/jobs/WorkerPool.hpp"
#include "engine/navigation/NavMesh.hpp"

using namespace N2Engine::AI;
using N2Engine::Jobs::WorkerPool;
using N2Engine::Math::Vector3;

namespace
{
    /// Triangles that face up, or out
    struct Ground
    {
        std::vector<Vector3> vertices;
        std::vector<std::uint32_t> indices;

        /// Corners counterclockwise as seen from the front
        void Quad(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Vector3 &d)
        {
            const auto first = static_cast<std::uint32_t>(vertices.size());
            vertices.insert(vertices.end(), {a, b, c, d});
            for (const std::uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
            {
                indices.push_back(first + corner);
            }
        }

        void Floor(const float x0, const float z0, const float x1, const float z1, const float y = 0)
        {
            Quad({x0, y, z0}, {x0, y, z1}, {x1, y, z1}, {x1, y, z0});
        }

        void Box(const Vector3 &low, const Vector3 &high)
        {
            Floor(low.x, low.z, high.x, high.z, high.y);
            Quad({low.x, low.y, high.z}, {high.x, low.y, high.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z});
            Quad({high.x, low.y, low.z}, {low.x, low.y, low.z}, {low.x, high.y, low.z}, {high.x, high.y, low.z});
            Quad({high.x, low.y, high.z}, {high.x, low.y, low.z}, {high.x, high.y, low.z}, {high.x, high.y, high.z});
            Quad({low.x, low.y, low.z}, {low.x, low.y, high.z}, {low.x, high.y, high.z}, {low.x, high.y, low.z});
        }

        [[nodiscard]] std::shared_ptr<NavMesh> Bake(const NavMeshSettings &settings = {}, const unsigned workers = 0) const
        {
            WorkerPool pool(workers);
            auto mesh = NavMesh::Bake(vertices, indices, settings, pool);
            EXPECT_TRUE(mesh.has_value()) << (mesh ? "" : mesh.error());
            return mesh.value_or(nullptr);
        }
    };

    /// 40 by 40 with a wall across the middle that is open at its +X end, 4 wide
    Ground RoomWithAWall()
    {
        Ground ground;
        ground.Floor(-20, -20, 20, 20);
        ground.Box({-20, 0, -0.5f}, {16, 3, 0.5f});
        return ground;
    }

    float Length(const std::vector<Vector3> &corners)
    {
        float length = 0;
        for (std::size_t i = 1; i < corners.size(); ++i)
        {
            length += std::hypot(corners[i].x - corners[i - 1].x, corners[i].y - corners[i - 1].y, corners[i].z - corners[i - 1].z);
        }
        return length;
    }

    class NavMeshTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!NavMesh::IsInBuild())
            {
                GTEST_SKIP() << "this build has no navigation module";
            }
        }
    };
}

TEST_F(NavMeshTest, APathGoesAroundAWallAndKeepsTheAgentsRadiusFromIt)
{
    const auto mesh = RoomWithAWall().Bake();
    ASSERT_NE(mesh, nullptr);
    std::vector<Vector3> corners;
    ASSERT_EQ(mesh->FindPath({-10, 0, -5}, {-10, 0, 5}, corners), NavPathStatus::Complete);
    ASSERT_GE(corners.size(), 3u);
    EXPECT_NEAR(corners.front().z, -5, 0.01f);
    EXPECT_NEAR(corners.back().z, 5, 0.01f);
    const float turn = std::ranges::max(corners, {}, [](const Vector3 &at) { return at.x; }).x;
    EXPECT_GT(turn, 16.3f);
    EXPECT_LT(turn, 17.2f);
    EXPECT_NEAR(Length(corners), 2 * std::hypot(26.6f, 4.5f) + 1, 1.5f);

    ASSERT_EQ(mesh->FindPath({-10, 0, -5}, {12, 0, -5}, corners), NavPathStatus::Complete);
    EXPECT_NEAR(Length(corners), 22, 0.05f);
    EXPECT_EQ(mesh->FindPath({-10, 30, -5}, {12, 0, -5}, corners), NavPathStatus::None);
    EXPECT_TRUE(corners.empty());
    EXPECT_EQ(mesh->FindPath({std::nanf(""), 0, 0}, {12, 0, -5}, corners), NavPathStatus::None);
}

TEST_F(NavMeshTest, WhatIsTooSteepTooHighOrTooLowIsNotWalkedOn)
{
    Ground ground;
    ground.Floor(-20, -10, 0, 10);
    // Along x from 0: a ramp of 30 degrees and one of 60, both up to 4; then steps of 0.3 and a wall of 1
    ground.Quad({0, 0, -10}, {0, 0, -4}, {6.93f, 4, -4}, {6.93f, 4, -10});
    ground.Floor(6.93f, -10, 14, -4, 4);
    ground.Quad({0, 0, 4}, {0, 0, 10}, {2.31f, 4, 10}, {2.31f, 4, 4});
    ground.Floor(2.31f, 4, 14, 10, 4);
    ground.Box({-20, 0, -18}, {-14, 0.3f, -10});
    ground.Box({-8, 0, -18}, {-2, 1.0f, -10});
    const auto mesh = ground.Bake();
    ASSERT_NE(mesh, nullptr);
    std::vector<Vector3> corners;
    EXPECT_EQ(mesh->FindPath({-10, 0, 0}, {11, 4, -7}, corners), NavPathStatus::Complete);
    EXPECT_EQ(mesh->FindPath({-10, 0, 0}, {11, 4, 7}, corners), NavPathStatus::Partial);
    EXPECT_LT(corners.back().x, 0.5f);
    EXPECT_EQ(mesh->FindPath({-10, 0, 0}, {-17, 0.3f, -14}, corners), NavPathStatus::Complete);
    EXPECT_EQ(mesh->FindPath({-10, 0, 0}, {-5, 1, -14}, corners), NavPathStatus::Partial);
    const auto onRamp = mesh->NearestPoint({3.46f, 2.5f, -7});
    ASSERT_TRUE(onRamp.has_value());
    EXPECT_NEAR(onRamp->y, 2, 0.3f);

    // Under a table of 1.5 an agent of 2 does not fit, and one of 1 does
    Ground low;
    low.Floor(-10, -10, 10, 10);
    low.Box({-3, 1.5f, -3}, {3, 1.7f, 3});
    const auto tall = low.Bake();
    const auto small = low.Bake({.agentHeight = 1.0f});
    ASSERT_NE(tall, nullptr);
    ASSERT_NE(small, nullptr);
    EXPECT_FALSE(tall->NearestPoint({0, 0, 0}, 1).has_value());
    EXPECT_TRUE(small->NearestPoint({0, 0, 0}, 1).has_value());
}

TEST_F(NavMeshTest, WalkingSlidesAlongTheEdgeAndARayStopsThere)
{
    const auto mesh = RoomWithAWall().Bake();
    ASSERT_NE(mesh, nullptr);
    const auto hit = mesh->Raycast({0, 0, -5}, {0, 0, 5});
    ASSERT_TRUE(hit.has_value());
    EXPECT_NEAR(hit->z, -1.0f, 0.35f);
    EXPECT_FALSE(mesh->Raycast({0, 0, -5}, {8, 0, -5}).has_value());
    EXPECT_FALSE(mesh->Raycast({-18, 0, -18}, {18, 0, -3}).has_value()); // through all it is made of on this side

    Vector3 at{0, 0, -1.5f};
    for (int i = 0; i < 50; ++i)
    {
        const auto next = mesh->Walk(at, {at.x + 0.1f, at.y, at.z + 0.1f});
        ASSERT_TRUE(next.has_value());
        at = *next;
    }
    EXPECT_NEAR(at.x, 5, 0.2f);
    EXPECT_NEAR(at.z, -1.0f, 0.35f);
    EXPECT_FALSE(mesh->Walk({0, 50, 0}, {1, 50, 0}).has_value());
}

TEST_F(NavMeshTest, ALargeGroundIsManyTilesAndTheBakeDoesNotDependOnTheWorkers)
{
    Ground ground = RoomWithAWall();
    ground.Floor(-120, 20, 120, 100); // with an edge on the first floor's
    for (int i = 0; i < 200; ++i)
    {
        const float x = -115.0f + static_cast<float>(i % 20) * 12;
        const float z = 25.0f + static_cast<float>(i / 20) * 7;
        ground.Box({x, 0, z}, {x + 2, 2, z + 2});
    }
    const auto alone = ground.Bake({}, 0);
    const auto shared = ground.Bake({}, 3);
    ASSERT_NE(alone, nullptr);
    ASSERT_NE(shared, nullptr);
    EXPECT_GT(alone->GetTileCount(), 30u);
    EXPECT_EQ(alone->ToBytes(), shared->ToBytes());
    std::vector<Vector3> corners;
    ASSERT_EQ(alone->FindPath({-10, 0, -5}, {112, 0, 97}, corners), NavPathStatus::Complete);
    EXPECT_GT(Length(corners), std::hypot(122.0f, 102.0f));
    EXPECT_LT(Length(corners), 230);
    for (int i = 0; i < 100; ++i)
    {
        const float a = static_cast<float>(i) / 100;
        const Vector3 at = alone->PointAt(a, std::fmod(a * 7, 1.0f), std::fmod(a * 31, 1.0f));
        const auto near = alone->NearestPoint(at, 0.5f);
        ASSERT_TRUE(near.has_value());
        EXPECT_NEAR(near->x, at.x, 0.1f);
        EXPECT_NEAR(near->z, at.z, 0.1f);
    }
}

TEST_F(NavMeshTest, ManyThreadsMayAskAtOnce)
{
    const auto mesh = RoomWithAWall().Bake();
    ASSERT_NE(mesh, nullptr);
    std::vector<Vector3> expected;
    ASSERT_EQ(mesh->FindPath({-10, 0, -5}, {-10, 0, 5}, expected), NavPathStatus::Complete);
    WorkerPool pool(3, std::chrono::nanoseconds(0));
    std::vector<int> same(200);
    pool.ParallelFor(same.size(), 1,
                     [&](const N2Engine::Jobs::JobRange &range)
                     {
                         std::vector<Vector3> corners;
                         (void)mesh->FindPath({-10, 0, -5}, {-10, 0, 5}, corners);
                         same[range.begin] = std::ranges::equal(corners, expected, [](const Vector3 &a, const Vector3 &b)
                                                                { return a.x == b.x && a.y == b.y && a.z == b.z; });
                     });
    EXPECT_EQ(std::ranges::count(same, 1), 200);
}

TEST_F(NavMeshTest, AFileGivesTheSameMeshAndADamagedOneIsRefused)
{
    const auto mesh = RoomWithAWall().Bake({.agentRadius = 0.6f, .minArea = 3});
    ASSERT_NE(mesh, nullptr);
    const std::vector<std::byte> bytes = mesh->ToBytes();
    const auto again = NavMesh::FromBytes(bytes);
    ASSERT_TRUE(again.has_value()) << again.error();
    EXPECT_EQ((*again)->GetSettings(), mesh->GetSettings());
    EXPECT_EQ((*again)->ToBytes(), bytes);
    std::vector<Vector3> a, b;
    ASSERT_EQ(mesh->FindPath({-10, 0, -5}, {-10, 0, 5}, a), NavPathStatus::Complete);
    ASSERT_EQ((*again)->FindPath({-10, 0, -5}, {-10, 0, 5}, b), NavPathStatus::Complete);
    ASSERT_EQ(a.size(), b.size());
    EXPECT_EQ(a[1].x, b[1].x);

    for (std::size_t length = 0; length < bytes.size(); length += 1 + length / 7)
    {
        EXPECT_FALSE(NavMesh::FromBytes(std::span(bytes).first(length)).has_value());
    }
    auto other = bytes;
    other[4] = std::byte{9};
    const auto newer = NavMesh::FromBytes(other);
    ASSERT_FALSE(newer.has_value());
    EXPECT_NE(newer.error().find("bake it again"), std::string::npos) << newer.error();

    // Someone who can make the hash fit still cannot make it read outside of itself
    std::uint32_t random = 1;
    const auto next = [&] { return random = random * 1664525u + 1013904223u; };
    std::size_t accepted = 0;
    for (int i = 0; i < 20000; ++i)
    {
        auto changed = bytes;
        for (int n = 0; n < 3; ++n)
        {
            const std::size_t at = 8 + (next() >> 8) % (changed.size() - 16);
            changed[at] = static_cast<std::byte>(next() >> 16);
        }
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (std::size_t n = 0; n + 8 < changed.size(); ++n)
        {
            hash = (hash ^ std::to_integer<std::uint64_t>(changed[n])) * 0x100000001b3ull;
        }
        for (std::size_t n = 0; n < 8; ++n)
        {
            changed[changed.size() - 8 + n] = static_cast<std::byte>(hash >> (8 * n));
        }
        if (const auto read = NavMesh::FromBytes(changed))
        {
            ++accepted;
            (void)(*read)->FindPath({-10, 0, -5}, {-10, 0, 5}, b);
            const Vector3 from{static_cast<float>(i % 39) - 19, 0, static_cast<float>(i % 37) - 18};
            (void)(*read)->Raycast(from, {-from.z, 0, from.x}); // some lead in a circle
            (void)(*read)->Walk(from, {from.x + 1, 0, from.z + 1});
            (void)(*read)->GetTriangles();
        }
    }
    EXPECT_GT(accepted, 0u);
}

TEST_F(NavMeshTest, ACellSizeFitsTheAgentOrIsRefused)
{
    Ground floor;
    floor.Floor(0, 0, 10, 10);
    WorkerPool pool(0);
    const auto keptOff = [&](const NavMeshSettings &settings) -> float
    {
        const auto mesh = NavMesh::Bake(floor.vertices, floor.indices, settings, pool);
        EXPECT_TRUE(mesh.has_value()) << mesh.error();
        const auto edge = mesh ? (*mesh)->NearestPoint({0, 0, 5}, 10) : std::nullopt;
        return edge ? edge->x : -1.0f;
    };
    // Tall for its radius: a third of that would be too fine to measure the room above
    const NavMeshSettings tall{.agentRadius = 0.1f, .agentHeight = 10};
    EXPECT_GT(tall.GetCellSize(), 0.05f);
    EXPECT_GE(keptOff(tall), 0.1f);
    EXPECT_FLOAT_EQ(NavMeshSettings{}.GetCellSize(), 0.5f / 3.0f) << "an ordinary agent's is as it was";
    // The finest there is for this radius still keeps all of it
    const float kept = keptOff({.agentRadius = 1.5f, .agentHeight = 1, .maxStep = 0.1f, .cellSize = 0.012f});
    EXPECT_GE(kept, 1.5f);
    EXPECT_LT(kept, 1.6f);

    for (const NavMeshSettings &fine : {NavMeshSettings{.agentRadius = 1.5f, .agentHeight = 1, .maxStep = 0.1f, .cellSize = 0.01f},
                                        NavMeshSettings{.agentRadius = 0.2f, .agentHeight = 2, .cellSize = 0.01f}})
    {
        const auto mesh = NavMesh::Bake(floor.vertices, floor.indices, fine, pool);
        ASSERT_FALSE(mesh.has_value());
        EXPECT_NE(mesh.error().find("too small for an agent of this size"), std::string::npos) << mesh.error();
    }
}

TEST_F(NavMeshTest, WhatCannotBeBakedSaysWhy)
{
    WorkerPool pool(0);
    const auto errorOf = [&](const Ground &ground, const NavMeshSettings &settings = {})
    {
        const auto mesh = NavMesh::Bake(ground.vertices, ground.indices, settings, pool);
        return mesh ? std::string() : mesh.error();
    };
    EXPECT_NE(errorOf({}).find("no triangles"), std::string::npos);
    Ground ceiling;
    ceiling.Quad({0, 0, 0}, {10, 0, 0}, {10, 0, 10}, {0, 0, 10}); // faces down
    EXPECT_NE(errorOf(ceiling).find("faces up"), std::string::npos);
    Ground floor;
    floor.Floor(0, 0, 10, 10);
    EXPECT_EQ(errorOf(floor), "");
    EXPECT_NE(errorOf(floor, {.maxSlope = 90}).find("slope"), std::string::npos);
    EXPECT_NE(errorOf(floor, {.agentRadius = std::nanf("")}).find("radius"), std::string::npos);
    Ground huge;
    huge.Floor(0, 0, 100000, 100000);
    EXPECT_NE(errorOf(huge).find("too large"), std::string::npos);
    Ground tower;
    tower.Floor(0, 0, 10, 10);
    tower.Floor(0, 0, 10, 10, 5000);
    EXPECT_NE(errorOf(tower).find("larger cell size"), std::string::npos);
    floor.vertices[0].x = std::nanf("");
    EXPECT_NE(errorOf(floor).find("finite"), std::string::npos);
    floor.indices[0] = 99;
    EXPECT_NE(errorOf(floor).find("does not exist"), std::string::npos);
}

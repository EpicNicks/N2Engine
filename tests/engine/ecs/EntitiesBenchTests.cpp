// Issue #563: what entities cost, and what the workers gain (docs/entities.html#bench). 10,000 and 100,000 entities with a
// position, a velocity and a lifetime. Each case prints one "[BENCH] kind=entities" line, which
// scripts/physics-bench-summary.py makes a table of in the CI job summary. Nothing judges a time. A build with assertions
// skips it.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#include "../rendering/MeshTestSupport.hpp"
#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/ecs/Steering.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/rendering/EntityLooks.hpp"
#include "engine/rendering/EntitySprites.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/SpriteBatcher.hpp"
#ifdef N2ENGINE_NETWORK_ENABLED
#include "engine/network/EntityReplication.hpp"
#endif

using namespace N2Engine::ECS;
using N2Engine::Jobs::WorkerPool;

namespace
{
    class EntitiesBenchTest : public ::testing::TestWithParam<int>
    {
    protected:
        void SetUp() override
        {
#ifndef NDEBUG
            GTEST_SKIP() << "timings are read from optimised builds only";
#endif
        }

        template <typename Work>
        static double Microseconds(const Work &work)
        {
            const auto start = std::chrono::steady_clock::now();
            work();
            return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        }

        static void Print(const char *name, const int entities, const unsigned workers, std::vector<double> microseconds)
        {
            std::ranges::sort(microseconds);
            std::printf("[BENCH] kind=entities case=%s entities=%d workers=%u median_us=%.0f worst_us=%.0f\n", name, entities,
                        workers, microseconds[microseconds.size() / 2], microseconds.back());
            std::fflush(stdout);
        }
    };
}

TEST_P(EntitiesBenchTest, SystemsWithAndWithoutWorkers)
{
    const int count = GetParam();
    const EntityTemplate with = EntityTemplate().With<Position>().With<Velocity>({1, 2, 3}).With<Lifetime>({1e9f});

    std::vector<unsigned> workerCounts{0, 1, WorkerPool::DefaultWorkerCount()};
    std::ranges::sort(workerCounts);
    workerCounts.erase(std::ranges::unique(workerCounts).begin(), workerCounts.end());
    for (const unsigned workers : workerCounts)
    {
        WorkerPool pool(workers);
        if (pool.WorkerCount() != workers)
        {
            continue; // a build without threads
        }
        Entities entities;
        std::vector<Entity> all;
        const double create = Microseconds([&] { entities.Create(with, static_cast<std::size_t>(count), &all); });
        // Light: what the engine's own two systems do. Heavy: tens of nanoseconds an entity, as steering would be.
        AddBuiltInSystems(entities);
        const auto run = [&](const char *name)
        {
            std::vector<double> times;
            for (int i = 0; i < 100; ++i)
            {
                times.push_back(Microseconds([&] { entities.Run(SystemStage::Fixed, 0.01f, pool); }));
            }
            Print(name, count, workers, times);
        };
        run("light");
        ASSERT_NEAR(entities.Get<Position>(all.back())->x, 1.0f, 1e-3f);
        entities.RemoveSystem("MoveSystem");
        entities.RemoveSystem("LifetimeSystem");
        entities.AddSystem({.name = "heavy",
                            .writes = {IdOf<Velocity>()},
                            .reads = {IdOf<Position>()},
                            .update = [](const ChunkView &chunk)
                            {
                                const auto velocities = chunk.Write<Velocity>();
                                const auto positions = chunk.Read<Position>();
                                for (std::size_t i = 0; i < chunk.Count(); ++i)
                                {
                                    const float angle = std::atan2(positions[i].y, positions[i].x) + velocities[i].z * 0.001f;
                                    velocities[i].x = std::cos(angle);
                                    velocities[i].y = std::sin(angle);
                                }
                            }});
        run("heavy");
        const double destroy = Microseconds([&] {
            for (const Entity entity : all)
            {
                entities.Destroy(entity);
            }
        });
        ASSERT_EQ(entities.Count(), 0u);
        if (workers == 0)
        {
            Print("create", count, workers, {create});
            Print("destroy", count, workers, {destroy});
        }
    }
}

// Half of the entities follow one of the others, eight each
TEST_P(EntitiesBenchTest, Attached)
{
    const int count = GetParam();
    for (const unsigned workers : {0u, WorkerPool::DefaultWorkerCount()})
    {
        WorkerPool pool(workers);
        if (pool.WorkerCount() != workers)
        {
            continue; // a build without threads
        }
        Entities entities;
        AddBuiltInSystems(entities);
        std::vector<Entity> parents;
        entities.Create(EntityTemplate().With<Position>().With<Velocity>({1, 2, 3}), static_cast<std::size_t>(count / 2), &parents);
        std::vector<Entity> children;
        for (std::size_t i = 0; i < parents.size(); i += 8)
        {
            EntityTemplate child = EntityTemplate().With<Parent>({.entity = parents[i], .position = {1, 0, 0}});
            ASSERT_EQ(Place(child, entities), AttachProblem::None);
            entities.Create(child, 8, &children);
        }
        std::vector<double> times;
        for (int i = 0; i < 100; ++i)
        {
            times.push_back(Microseconds([&] { entities.Run(SystemStage::Fixed, 0.01f, pool); }));
        }
        ASSERT_NEAR(entities.Get<Position>(children.back())->x, 2.0f, 1e-3f);
        Print("attached", count, workers, times);
    }
}

// What a Crowd with a mesh does before its draw call: an instance an entity, on the shared pool
TEST_P(EntitiesBenchTest, InstancesOfACrowd)
{
    const int count = GetParam();
    const auto scene = N2Engine::Scene::Create("EntitiesBenchScene");
    const auto object = N2Engine::GameObject::Create("Crowd");
    auto *const crowd = object->AddComponent<N2Engine::Rendering::Crowd>();
    crowd->SetStartCount(count);
    crowd->SetMaxCount(count);
    crowd->SetVelocity({1.0f, 0.0f, 1.0f});
    crowd->SetFaceVelocity(true);
    crowd->SetMesh(N2Engine::Rendering::Mesh::GetBuiltin(N2Engine::Rendering::BuiltinMesh::Cube));
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    std::vector<Renderer::Common::MeshInstance> instances;
    std::vector<double> times;
    for (int i = 0; i < 30; ++i)
    {
        times.push_back(Microseconds([&] { crowd->BuildInstances(instances); }));
    }
    ASSERT_EQ(instances.size(), static_cast<std::size_t>(count));
    Print("instances", count, WorkerPool::Shared().WorkerCount(), times);
}

// Gathering the entities with a Look, in eight looks, for a camera that sees them all
TEST_P(EntitiesBenchTest, Looks)
{
    const int count = GetParam();
    Entities entities;
    for (int look = 0; look < 8; ++look)
    {
        entities.Create(EntityTemplate()
                            .With<Position>({0, 0, -10})
                            .With<Rotation>()
                            .With(Look{.mesh = N2Engine::Rendering::Mesh::GetBuiltinUUID(static_cast<N2Engine::Rendering::BuiltinMesh>(look % 2)),
                                       .material = look < 2 ? N2Engine::Math::UUID::ZERO : N2Engine::Math::UUID::Random()}),
                        static_cast<std::size_t>(count / 8));
    }
    MeshTestSupport::InstancingRenderer renderer;
    N2Engine::Camera camera;
    camera.SetPerspective(60.0f, 1.0f, 0.1f, 100.0f);
    N2Engine::Rendering::EntityLooks looks;
    std::vector<double> times;
    for (int i = 0; i < 30; ++i)
    {
        times.push_back(Microseconds([&] { looks.Begin(renderer, camera, entities); }));
    }
    ASSERT_EQ(N2Engine::Rendering::EntityLooks::GetFrameStats(&renderer).entities, static_cast<std::uint32_t>(count));
    Print("looks", count, WorkerPool::Shared().WorkerCount(), times);
}

// Drawing the entities with a Sprite, up to the renderer: a 2D game's, all at one depth, and those of a scene with depth, which
// have to be sorted. In four textures.
TEST_P(EntitiesBenchTest, Sprites)
{
    const int count = GetParam();
    for (const bool deep : {false, true})
    {
        Entities entities;
        std::vector<N2Engine::Math::UUID> textures(4);
        std::ranges::generate(textures, [] { return N2Engine::Math::UUID::Random(); });
        for (int i = 0; i < count; ++i)
        {
            entities.Create(EntityTemplate()
                                .With<Position>({0, 0, deep ? -10.0f - static_cast<float>(i * 7919 % count) * 0.0005f : -10.0f})
                                .With(Sprite{.texture = textures[static_cast<std::size_t>(i / 100 % 4)]}));
        }
        MeshTestSupport::RecordingMeshRenderer renderer;
        N2Engine::Camera camera;
        camera.SetPerspective(60.0f, 1.0f, 0.1f, 100.0f);
        N2Engine::Rendering::EntitySprites sprites;
        N2Engine::Rendering::SpriteBatcher batcher;
        std::vector<double> gather;
        std::vector<double> draw;
        for (int i = 0; i < 20; ++i)
        {
            gather.push_back(Microseconds([&] { sprites.Begin(renderer, camera, entities); }));
            if (deep)
            {
                continue; // a draw for nearly each one: nothing to measure here
            }
            draw.push_back(Microseconds([&]
            {
                batcher.BeginPass(renderer, Renderer::Common::RenderState::Transparent());
                sprites.DrawRest(batcher);
                batcher.EndPass();
            }));
        }
        ASSERT_EQ(N2Engine::Rendering::EntitySprites::GetFrameStats(&renderer).drawn, static_cast<std::uint32_t>(count));
        Print(deep ? "sprites_deep" : "sprites", count, WorkerPool::Shared().WorkerCount(), gather);
        if (!deep)
        {
            Print("sprites_draw", count, WorkerPool::Shared().WorkerCount(), draw);
        }
    }
}

// Entities on their way through a loose crowd, two units apart: "steer" goes round the others, "steer_alone" does not look. "near"
// is one question from outside.
TEST_P(EntitiesBenchTest, Steering)
{
    const int count = GetParam();
    const int wide = static_cast<int>(std::sqrt(static_cast<float>(count)));
    for (const bool alone : {true, false})
    {
        std::vector<unsigned> workerCounts{0, WorkerPool::DefaultWorkerCount()};
        workerCounts.erase(std::ranges::unique(workerCounts).begin(), workerCounts.end());
        for (const unsigned workers : workerCounts)
        {
            WorkerPool pool(workers);
            Entities entities;
            AddBuiltInSystems(entities);
            for (int i = 0; i < count; ++i)
            {
                const float x = static_cast<float>(i % wide) * 2.0f;
                const float z = static_cast<float>(i / wide) * 2.0f;
                const float side = i % 2 == 0 ? 50.0f : -50.0f;
                entities.Create(EntityTemplate()
                                    .With<Position>({x, 0, z})
                                    .With<Velocity>()
                                    .With<Body>()
                                    .With(N2Engine::ECS::Steering{.spacing = alone ? 0.0f : 0.25f, .lookAhead = alone ? 0.0f : 1.0f})
                                    .With(Seek{.target = {x + side, 0, z}}));
            }
            std::vector<double> times;
            std::vector<double> questions;
            for (int i = 0; i < 60; ++i)
            {
                times.push_back(Microseconds([&] { entities.Run(SystemStage::Fixed, 1.0f / 60.0f, pool); }));
                std::size_t found = 0;
                questions.push_back(Microseconds([&] { found = Near(entities, {static_cast<float>(wide), 0, static_cast<float>(wide)}, 5.0f).size(); }));
                ASSERT_GT(found, 0u);
            }
            Print(alone ? "steer_alone" : "steer", count, workers, times);
            if (!alone && workers == 0)
            {
                Print("near", count, workers, questions);
            }
        }
    }
}

#ifdef N2ENGINE_NETWORK_ENABLED
// Entities with a Networked, a tenth of which move: what a send tick costs the server for itself and for each client, and an
// update and the showing cost a client
TEST_P(EntitiesBenchTest, Networked)
{
    using namespace N2Engine::Network;
    const auto count = std::min(static_cast<std::size_t>(GetParam()), kMaxNetworkedEntities);
    Entities store;
    std::vector<Entity> all;
    store.Create(EntityTemplate().With<Position>().With<Rotation>().With<Look>().With<Networked>(), count, &all);
    ServerEntityReplicator server;
    server.AddClient(1);
    Entities there;
    ClientEntityReplicator client;
    std::vector<double> read, build, apply;
    std::uint32_t tick = 0;
    const auto step = [&]
    {
        tick += 2;
        read.push_back(Microseconds([&] { server.BeginTick(&store, tick); }));
        std::vector<std::vector<std::uint8_t>> messages;
        build.push_back(Microseconds([&] { messages = server.BuildForClient(1, tick * 16'667ull, 1100, std::nullopt); }));
        apply.push_back(Microseconds(
            [&]
            {
                for (const auto &message : messages)
                {
                    ASSERT_TRUE(client.OnUpdate(there, message));
                }
                client.NoteTick(tick);
                client.Show(there, tick - 6.0, 60.0);
            }));
        if (client.AckPending())
        {
            ASSERT_TRUE(server.OnAck(1, *DecodeEntityAck(client.TakeAck())));
        }
    };
    for (int i = 0; i < 2000 && there.Count() < count; ++i)
    {
        step();
    }
    ASSERT_EQ(there.Count(), count);
    read.clear();
    build.clear();
    apply.clear();
    for (int i = 0; i < 100; ++i)
    {
        for (std::size_t e = 0; e < count; e += 10)
        {
            store.Get<Position>(all[e])->x += 0.1f;
        }
        step();
    }
    Print("net_read", static_cast<int>(count), 0, read);
    Print("net_build", static_cast<int>(count), 0, build);
    Print("net_show", static_cast<int>(count), 0, apply);
}
#endif

INSTANTIATE_TEST_SUITE_P(Counts, EntitiesBenchTest, ::testing::Values(10000, 100000));

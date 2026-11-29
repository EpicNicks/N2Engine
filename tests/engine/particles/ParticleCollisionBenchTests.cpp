// Issue #478: what per-particle collision costs (docs/particles.html#collision-bench). One system of 1,000, 5,000 and
// 10,000 particles lies on a floor, so every particle casts a ray and hits in every tick; the same system with collision
// off is the baseline. Each prints one "[BENCH] kind=particles" line, which scripts/physics-bench-summary.py makes a table
// of in the CI job summary. Nothing judges a time. A build with assertions skips it: its numbers would say nothing, and it
// is slow there.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <math/Vector3.hpp>

#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Layers.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/rendering/ParticleSystem.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#ifdef N2ENGINE_JOLT_ENABLED
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/jolt/JoltBackend.hpp"
#endif

using namespace N2Engine;
using Math::Vector2;
using Math::Vector3;
using Rendering::ParticleSystem;

namespace
{
    enum class Colliders
    {
        None,
        Flat,  ///< a 2D floor (Box2D)
        Solid, ///< a 3D floor (Jolt)
    };

    class ParticleCollisionBenchTest : public ::testing::TestWithParam<int>
    {
    protected:
        static constexpr int kSettleTicks = 60;   // the particles fall 2 units in about 32
        static constexpr int kMeasuredTicks = 60;

        void SetUp() override
        {
#ifndef NDEBUG
            GTEST_SKIP() << "timings are read from optimised builds only";
#endif
            Layers::ResetToDefaults();
            Application::GetInstance().Set3DPhysicsBackend(nullptr);
            Time::SetTimeScale(1.0f);
            ASSERT_TRUE(Time::SetFixedTimestep(0.02));
        }

        void TearDown() override
        {
            Unload();
            Application::GetInstance().Set3DPhysicsBackend(nullptr);
        }

        static void Unload()
        {
            SceneManager::AddScene(Scene::Create("ParticleCollisionBench_Teardown"), true);
            SceneManager::ProcessAnyPendingSceneChange();
        }

        /// Builds the scene, lets the particles settle, times kMeasuredTicks ticks and prints the line
        static void Run(const Colliders colliders, const int particles)
        {
            const char *name = colliders == Colliders::None ? "none" : colliders == Colliders::Flat ? "2d" : "3d";
            SceneManager::AddScene(Scene::Create(std::string("ParticleCollisionBench_") + name), true);
            SceneManager::ProcessAnyPendingSceneChange();
            Scene *scene = SceneManager::GetCurScene();

            const auto add = [scene](const std::string &objectName, const Vector3 &position)
            {
                auto object = GameObject::Create(objectName);
                object->CreatePositionable();
                object->GetPositionable()->SetPosition(position);
                scene->AddRootGameObject(object);
                return object;
            };
            // A floor whose top is at y = 0, 20 wide
            if (colliders == Colliders::Flat)
            {
                add("Floor2D", Vector3(0.0f, -0.5f, 0.0f))
                    ->AddComponent<Physics2D::BoxCollider2D>()
                    ->SetHalfExtents(Vector2(10.0f, 0.5f));
            }
#ifdef N2ENGINE_JOLT_ENABLED
            if (colliders == Colliders::Solid)
            {
                add("Floor3D", Vector3(0.0f, -0.5f, 0.0f))
                    ->AddComponent<Physics::BoxCollider>()
                    ->SetHalfExtents(Vector3(10.0f, 0.5f, 10.0f));
            }
#endif
            auto *system = add("Sparks", Vector3(0.0f, 2.0f, 0.0f))->AddComponent<ParticleSystem>();
            system->maxParticles = particles;
            system->emissionRate = 0.0f;
            system->lifetimeMin = 100.0f;
            system->lifetimeMax = 100.0f;
            system->speedMin = 0.0f;
            system->speedMax = 0.0f;
            system->shape = Particles::EmitterShape::Box;
            system->boxSize = Vector3(18.0f, 0.1f, 18.0f);
            system->collideWith2D = colliders == Colliders::Flat;
            system->collideWith3D = colliders == Colliders::Solid;
            system->collisionRadius = 0.05f;
            system->bounce = 0.0f;
            scene->ProcessAttachQueue();
            ASSERT_EQ(system->GetActiveBackendName(), "CPU");
            system->EmitBurst(particles);

            std::vector<double> microseconds;
            std::size_t hits = 0;
            for (int tick = 0; tick < kSettleTicks + kMeasuredTicks; ++tick)
            {
                scene->ProcessAttachQueue();
                const auto start = std::chrono::steady_clock::now();
                ASSERT_EQ(Application::GetInstance().StepTicks(1), 1u);
                const auto end = std::chrono::steady_clock::now();
                scene->ProcessDestroyed();
                if (tick >= kSettleTicks)
                {
                    microseconds.push_back(std::chrono::duration<double, std::micro>(end - start).count());
                    hits = std::max(hits, system->GetCollisionCount());
                }
            }
            ASSERT_EQ(system->GetAliveCount(), static_cast<std::size_t>(particles));
            if (colliders != Colliders::None)
            {
                EXPECT_GT(hits, static_cast<std::size_t>(particles) / 2) << name << ": the bench must measure collisions";
            }
            std::ranges::sort(microseconds);
            std::printf("[BENCH] kind=particles colliders=%s particles=%d hits=%zu median_us=%.0f worst_us=%.0f\n", name,
                        particles, hits, microseconds[microseconds.size() / 2], microseconds.back());
            std::fflush(stdout);
            Unload();
        }
    };
}

TEST_P(ParticleCollisionBenchTest, WithoutCollision)
{
    Run(Colliders::None, GetParam());
}

#ifdef N2ENGINE_BOX2D_ENABLED
TEST_P(ParticleCollisionBenchTest, OnA2DFloor)
{
    Run(Colliders::Flat, GetParam());
}
#endif

#ifdef N2ENGINE_JOLT_ENABLED
TEST_P(ParticleCollisionBenchTest, OnA3DFloor)
{
    auto backend = std::make_unique<Physics::JoltBackend>();
    ASSERT_TRUE(backend->Initialize());
    Application::GetInstance().Set3DPhysicsBackend(std::move(backend));
    Run(Colliders::Solid, GetParam());
}
#endif

INSTANTIATE_TEST_SUITE_P(Counts, ParticleCollisionBenchTest, ::testing::Values(1000, 5000, 10000));

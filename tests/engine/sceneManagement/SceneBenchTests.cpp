// Issue #563: what the scene's own bookkeeping costs (docs/scenes.html#scene-bench), with no physics, scripts or drawing in
// it. 1,000 and 10,000 root objects, each with a transform and three components: one that draws nothing, one that has no
// per-frame callback and, on one object in ten, one that does (the others get a second idle one). Each case prints one
// "[BENCH] kind=scene" line, which scripts/physics-bench-summary.py makes a table of in the CI job summary. Nothing judges
// a time. A build with assertions skips it: its numbers would say nothing, and it is slow there.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <math/Vector3.hpp>

#include "../rendering/MeshTestSupport.hpp"
#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/IRenderable.hpp"
#include "engine/Positionable.hpp"

using namespace N2Engine;

namespace
{
    class IdleComponent final : public Component
    {
    public:
        explicit IdleComponent(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "SceneBench_Idle"; }
    };

    class UpdatingComponent final : public Component
    {
    public:
        explicit UpdatingComponent(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "SceneBench_Updating"; }
        void OnUpdate() override { ++updates; }

        std::size_t updates = 0;
    };

    // A renderable that is collected and asked to draw, and draws nothing
    class EmptyRenderable final : public IRenderable
    {
    public:
        explicit EmptyRenderable(GameObject &gameObject) : IRenderable(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "SceneBench_Renderable"; }
        void Render(Renderer::Common::IRenderer *) override { ++draws; }
        void InitializeRenderResources(Renderer::Common::IRenderer *) override {}
        void CleanupRenderResources(Renderer::Common::IRenderer *) override {}

        std::size_t draws = 0;
    };

    class SceneBenchTest : public ::testing::TestWithParam<int>
    {
    protected:
        static constexpr int kRounds = 3;   // of attach and destroy, each with a scene of its own
        static constexpr int kFrames = 60;  // of the per-frame cases, in the last round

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

        static void Print(const char *name, const int objects, std::vector<double> microseconds)
        {
            std::ranges::sort(microseconds);
            std::printf("[BENCH] kind=scene case=%s objects=%d median_us=%.0f worst_us=%.0f\n", name, objects,
                        microseconds[microseconds.size() / 2], microseconds.back());
            std::fflush(stdout);
        }
    };
}

TEST_P(SceneBenchTest, Bookkeeping)
{
    const int objects = GetParam();
    std::vector<double> attach;
    std::vector<double> frame;
    std::vector<double> render;
    std::vector<double> move;
    std::vector<double> destroy;

    for (int round = 0; round < kRounds; ++round)
    {
        const auto scene = Scene::Create("SceneBench");
        std::vector<GameObject::Ptr> all;
        std::vector<UpdatingComponent *> updating;
        std::vector<EmptyRenderable *> renderables;
        for (int i = 0; i < objects; ++i)
        {
            auto object = GameObject::Create("Object");
            object->CreatePositionable();
            renderables.push_back(object->AddComponent<EmptyRenderable>());
            object->AddComponent<IdleComponent>();
            if (i % 10 == 0)
            {
                updating.push_back(object->AddComponent<UpdatingComponent>());
            }
            else
            {
                object->AddComponent<IdleComponent>();
            }
            all.push_back(std::move(object));
        }

        attach.push_back(Microseconds([&] {
            for (const auto &object : all)
            {
                scene->AddRootGameObject(object);
            }
            scene->ProcessAttachQueue();
        }));
        ASSERT_EQ(scene->GetRootGameObjectCount(), static_cast<std::size_t>(objects));
        ASSERT_EQ(scene->FindObjectsByType<IdleComponent>().size(), static_cast<std::size_t>(objects * 2 - objects / 10));

        if (round == kRounds - 1)
        {
            MeshTestSupport::RecordingMeshRenderer renderer;
            const Camera camera;
            for (int i = 0; i < kFrames; ++i)
            {
                frame.push_back(Microseconds([&] {
                    scene->FixedUpdate();
                    scene->Update();
                    scene->LateUpdate();
                }));
                render.push_back(Microseconds([&] { scene->Render(&renderer, camera); }));
                const Math::Vector3 position(static_cast<float>(i + 1), 0.0f, 0.0f);
                move.push_back(Microseconds([&] {
                    for (const auto &object : all)
                    {
                        object->GetPositionable()->SetPosition(position);
                    }
                }));
            }
            ASSERT_EQ(updating.back()->updates, static_cast<std::size_t>(kFrames));
            ASSERT_EQ(renderables.back()->draws, static_cast<std::size_t>(kFrames));
        }

        destroy.push_back(Microseconds([&] {
            for (const auto &object : all)
            {
                object->Destroy();
            }
            scene->ProcessDestroyed();
        }));
        ASSERT_EQ(scene->GetRootGameObjectCount(), 0u);
        ASSERT_TRUE(all.back()->IsTornDown());
    }

    Print("attach", objects, attach);
    Print("frame", objects, frame);
    Print("render", objects, render);
    Print("move", objects, move);
    Print("destroy", objects, destroy);
}

INSTANTIATE_TEST_SUITE_P(Counts, SceneBenchTest, ::testing::Values(1000, 10000));

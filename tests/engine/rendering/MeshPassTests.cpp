// Issue #563 (docs/meshes.html#batching): Scene::Render leaves out the MeshRenderers out of the camera's view and draws alike
// opaque ones as instances of one mesh. What is asked of the renderer is recorded by a fake; the pictures are compared on the
// headless software renderer. GetComponent's twin for moves: an object without physics is not searched for it.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <math/Constants.hpp>
#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>
#include <renderer/software/SoftwareRenderer.hpp>

#include "MeshTestSupport.hpp"
#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/physics2d/SoftBody2D.hpp"
#include "engine/rendering/MeshPass.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#endif

using namespace N2Engine;
using namespace N2Engine::Rendering;
using Math::Vector3;
using MeshTestSupport::RecordingMeshRenderer;

namespace
{
    /// One draw call: how many copies, of what
    struct Call
    {
        Renderer::Common::IMesh *mesh = nullptr;
        std::size_t copies = 0; // 0 for a DrawMesh
        Renderer::Common::RenderState state;
        std::vector<Renderer::Common::MeshInstance> instances;
    };

    class InstancingRenderer final : public RecordingMeshRenderer
    {
    public:
        using IRenderer::DrawMesh;
        void DrawMesh(Renderer::Common::IMesh *mesh, const float *model, Renderer::Common::IMaterial *material,
                      const Renderer::Common::RenderState &state, const Renderer::Common::IndexRange &range) override
        {
            calls.push_back(Call{mesh, 0, state, {}});
            RecordingMeshRenderer::DrawMesh(mesh, model, material, state, range);
        }
        void DrawMeshInstanced(Renderer::Common::IMesh *mesh, const std::span<const Renderer::Common::MeshInstance> instances,
                               Renderer::Common::IMaterial *, const Renderer::Common::RenderState &state,
                               const Renderer::Common::IndexRange &) override
        {
            calls.push_back(Call{mesh, instances.size(), state, {instances.begin(), instances.end()}});
        }

        std::vector<Call> calls;
    };

    /// The settings of one test, put back afterwards
    struct SettingsGuard
    {
        MeshBatching batching = MeshPass::GetBatching();
        bool culling = MeshPass::IsCulling();
        ~SettingsGuard()
        {
            MeshPass::SetBatching(batching);
            MeshPass::SetCulling(culling);
        }
    };

    class MeshPassTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            MeshPass::SetBatching(MeshBatching::Runs);
            MeshPass::SetCulling(true);
            camera.SetPerspective(60.0f, 1.0f, 0.1f, 100.0f); // at the origin, looking down -Z
        }

        MeshRenderer *Add(const BuiltinMesh mesh, const Vector3 &position, std::shared_ptr<Material> material = nullptr)
        {
            auto object = GameObject::Create("Mesh");
            auto *renderer = object->AddComponent<MeshRenderer>();
            renderer->SetMesh(Mesh::GetBuiltin(mesh));
            if (material)
            {
                renderer->SetMaterial(0, std::move(material));
            }
            object->GetPositionable()->SetPosition(position);
            scene->AddRootGameObject(object);
            return renderer;
        }
        void AddRow(const BuiltinMesh mesh, const std::size_t count, const std::shared_ptr<Material> &material = nullptr)
        {
            for (std::size_t i = 0; i < count; ++i)
            {
                Add(mesh, Vector3(static_cast<float>(i) - 5.0f, 0.0f, -30.0f), material);
            }
        }
        void Render()
        {
            renderer.calls.clear();
            scene->Render(&renderer, camera);
        }
        [[nodiscard]] MeshPassStats Stats() const { return MeshPass::GetFrameStats(&renderer); }

        SettingsGuard guard;
        InstancingRenderer renderer;
        Camera camera;
        std::unique_ptr<Scene> scene = Scene::Create("MeshPass");
    };
}

TEST_F(MeshPassTest, ARunOfAlikeMeshesIsOneDraw)
{
    AddRow(BuiltinMesh::Cube, 12);
    Render();
    ASSERT_EQ(renderer.calls.size(), 1u);
    ASSERT_EQ(renderer.calls[0].copies, 12u);
    EXPECT_EQ(renderer.calls[0].state, Renderer::Common::RenderState::Opaque());
    for (std::size_t i = 0; i < 12; ++i)
    {
        EXPECT_FLOAT_EQ(renderer.calls[0].instances[i].model[3], static_cast<float>(i) - 5.0f) << "in the hierarchy's order";
        EXPECT_FLOAT_EQ(renderer.calls[0].instances[i].model[11], -30.0f);
    }
    EXPECT_EQ(Stats().meshes, 12u);
    EXPECT_EQ(Stats().batches, 1u);
    EXPECT_EQ(Stats().batched, 12u);
    EXPECT_EQ(Stats().culled, 0u);
}

TEST_F(MeshPassTest, AFewAreDrawnOneByOne)
{
    AddRow(BuiltinMesh::Cube, MeshPass::MinInstances - 1);
    Render();
    EXPECT_EQ(renderer.calls.size(), MeshPass::MinInstances - 1);
    EXPECT_EQ(renderer.calls[0].copies, 0u);
    EXPECT_EQ(Stats().batches, 0u);
}

TEST_F(MeshPassTest, AnotherMeshOrMaterialEndsARun)
{
    const auto red = Material::Create(ShadingModel::Unlit);
    AddRow(BuiltinMesh::Cube, 8);
    AddRow(BuiltinMesh::Cube, 9, red);
    AddRow(BuiltinMesh::Sphere, 10, red);
    AddRow(BuiltinMesh::Cube, 11);
    Render();
    ASSERT_EQ(renderer.calls.size(), 4u);
    EXPECT_EQ(renderer.calls[0].copies, 8u);
    EXPECT_EQ(renderer.calls[1].copies, 9u);
    EXPECT_EQ(renderer.calls[2].copies, 10u);
    EXPECT_EQ(renderer.calls[3].copies, 11u);
    EXPECT_EQ(renderer.calls[0].mesh, renderer.calls[3].mesh);
}

TEST_F(MeshPassTest, AnyGathersAlikeOnesFromEverywhere)
{
    for (int i = 0; i < 10; ++i)
    {
        Add(BuiltinMesh::Cube, Vector3(0.0f, 0.0f, -30.0f));
        Add(BuiltinMesh::Sphere, Vector3(1.0f, 0.0f, -30.0f));
    }
    Render();
    EXPECT_EQ(renderer.calls.size(), 20u) << "with Runs the order stays, so nothing is next to one like it";

    MeshPass::SetBatching(MeshBatching::Any);
    Render();
    ASSERT_EQ(renderer.calls.size(), 2u);
    EXPECT_EQ(renderer.calls[0].copies, 10u);
    EXPECT_EQ(renderer.calls[1].copies, 10u);

    MeshPass::SetBatching(MeshBatching::Off);
    Render();
    EXPECT_EQ(renderer.calls.size(), 20u);
}

TEST_F(MeshPassTest, MirroredOnesCullTheOtherFace)
{
    AddRow(BuiltinMesh::Cube, 10);
    auto *mirrored = Add(BuiltinMesh::Cube, Vector3(0.0f, 2.0f, -30.0f));
    mirrored->GetGameObject().GetPositionable()->SetScale(Vector3(-1.0f, 1.0f, 1.0f));
    Render();
    ASSERT_EQ(renderer.calls.size(), 2u);
    EXPECT_EQ(renderer.calls[0].copies, 10u);
    EXPECT_EQ(renderer.calls[0].state.cull, Renderer::Common::CullMode::Back);
    EXPECT_EQ(renderer.calls[1].copies, 1u);
    EXPECT_EQ(renderer.calls[1].state.cull, Renderer::Common::CullMode::Front);
}

TEST_F(MeshPassTest, WhatIsOutOfViewIsLeftOut)
{
    Add(BuiltinMesh::Cube, Vector3(0.0f, 0.0f, -10.0f));
    Add(BuiltinMesh::Cube, Vector3(0.0f, 0.0f, 10.0f));    // behind
    Add(BuiltinMesh::Cube, Vector3(50.0f, 0.0f, -10.0f));  // to the right
    Add(BuiltinMesh::Cube, Vector3(0.0f, -50.0f, -10.0f)); // below
    Add(BuiltinMesh::Cube, Vector3(0.0f, 0.0f, -200.0f));  // past the far plane
    const auto glass = Material::Create(ShadingModel::Unlit);
    glass->SetAlphaMode(AlphaMode::Blend);
    Add(BuiltinMesh::Cube, Vector3(0.0f, 0.0f, 10.0f), glass); // the Transparent queue too
    Render();
    EXPECT_EQ(renderer.calls.size(), 1u);
    EXPECT_EQ(Stats().meshes, 1u);
    EXPECT_EQ(Stats().culled, 5u);

    MeshPass::SetCulling(false);
    Render();
    EXPECT_EQ(renderer.calls.size(), 6u);
}

TEST_F(MeshPassTest, WhatReachesIntoTheViewIsDrawn)
{
    // At -10 the view is 10 tan 30 = 5.77 to each side; the cube is 1 wide
    auto *edge = Add(BuiltinMesh::Cube, Vector3(6.0f, 0.0f, -10.0f));
    Render();
    EXPECT_EQ(renderer.calls.size(), 1u);
    // Too far now, unless it is turned or large
    Positionable *transform = edge->GetGameObject().GetPositionable();
    transform->SetPosition(Vector3(8.0f, 0.0f, -10.0f));
    Render();
    EXPECT_EQ(renderer.calls.size(), 0u);
    transform->SetScale(Vector3(6.0f, 1.0f, 1.0f));
    Render();
    EXPECT_EQ(renderer.calls.size(), 1u);
    transform->SetRotation(Math::Quaternion::FromAxisAngle(Vector3(0.0f, 0.0f, 1.0f), Math::Constants::HALF_PI));
    Render();
    EXPECT_EQ(renderer.calls.size(), 0u) << "its long side is upright";
}

TEST_F(MeshPassTest, ABatchKeepsItsGpuMeshWhenItsFirstObjectGoes)
{
    AddRow(BuiltinMesh::Cube, 20);
    Render();
    const int made = renderer.GetCounts().createdMeshes;
    for (int i = 0; i < 5; ++i)
    {
        scene->GetRootGameObjects().front()->Destroy();
        scene->ProcessDestroyed();
        Render();
    }
    ASSERT_EQ(renderer.calls.size(), 1u);
    EXPECT_EQ(renderer.calls[0].copies, 15u);
    EXPECT_EQ(renderer.GetCounts().createdMeshes, made);
    EXPECT_EQ(renderer.GetCounts().Destroys(), 0);
    scene.reset();
    EXPECT_EQ(renderer.GetCounts().createdMeshes, renderer.GetCounts().destroyedMeshes) << "the scene gives them up";
    EXPECT_EQ(renderer.GetCounts().createdMaterials, renderer.GetCounts().destroyedMaterials);
}

TEST_F(MeshPassTest, WhatIsNotDrawnAnyMoreIsGivenUp)
{
    AddRow(BuiltinMesh::Cube, 20);
    Render();
    for (const auto &object : std::vector(scene->GetRootGameObjects()))
    {
        object->Destroy();
    }
    scene->ProcessDestroyed();
    for (int i = 0; i < 300; ++i)
    {
        Render();
    }
    EXPECT_EQ(renderer.GetCounts().createdMeshes, renderer.GetCounts().destroyedMeshes);
}

TEST_F(MeshPassTest, ThePictureIsTheSame)
{
    const auto lit = Material::Create(ShadingModel::Lit);
    lit->SetBaseColor(Common::Color{0.9f, 0.4f, 0.2f, 1.0f});
    for (int i = 0; i < 60; ++i)
    {
        auto *mesh = Add(i % 20 < 14 ? BuiltinMesh::Cube : BuiltinMesh::Sphere,
                         Vector3(static_cast<float>(i % 10) - 4.5f, static_cast<float>(i / 10) - 2.5f, -8.0f), i < 30 ? lit : nullptr);
        Positionable *transform = mesh->GetGameObject().GetPositionable();
        transform->SetRotation(Math::Quaternion::FromAxisAngle(Vector3(0.0f, 1.0f, 0.0f), static_cast<float>(i) * 0.3f));
        transform->SetScale(Vector3(i % 7 == 0 ? -0.8f : 0.8f, 0.8f, 0.8f));
    }
    constexpr int Size = 128;
    const auto picture = [&](const MeshBatching batching, const bool culling)
    {
        MeshPass::SetBatching(batching);
        MeshPass::SetCulling(culling);
        Renderer::Software::SoftwareRenderer software;
        EXPECT_TRUE(software.Initialize(nullptr, Size, Size));
        software.Clear(0.0f, 0.0f, 0.0f, 1.0f);
        software.BeginFrame();
        software.SetViewProjection(camera.GetViewMatrix().Data(), camera.GetProjectionMatrix().Data());
        software.UpdateSceneLighting(scene->CollectLighting(), camera.GetPosition());
        scene->Render(&software, camera);
        software.EndFrame();
        software.Present();
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(Size) * Size * 4);
        software.ReadFramebuffer(rgba.data(), Size, Size);
        software.Shutdown();
        return rgba;
    };
    const auto plain = picture(MeshBatching::Off, false);
    std::size_t coloured = 0;
    for (std::size_t i = 0; i < plain.size(); i += 4)
    {
        coloured += plain[i] != 0 || plain[i + 1] != 0 || plain[i + 2] != 0;
    }
    EXPECT_GT(coloured, 1000u) << "there is something to compare";
    EXPECT_EQ(picture(MeshBatching::Off, true), plain);
    EXPECT_EQ(picture(MeshBatching::Runs, true), plain);
    EXPECT_EQ(picture(MeshBatching::Any, true), plain);
}

// Every component that Positionable::NotifyPhysicsComponents looks for says so when it is made: one that does not would no
// longer follow its object
TEST(PhysicsFollowTest, EveryPhysicsComponentIsLookedFor)
{
    const auto noted = [](const auto &add)
    {
        const auto object = GameObject::Create("Object");
        object->CreatePositionable();
        EXPECT_FALSE(object->MayHavePhysicsComponents());
        add(*object);
        return object->MayHavePhysicsComponents();
    };
    EXPECT_TRUE(noted([](GameObject &object) { object.AddComponent<Physics::Rigidbody>(); }));
    EXPECT_TRUE(noted([](GameObject &object) { object.AddComponent<Physics::BoxCollider>(); }));
    EXPECT_TRUE(noted([](GameObject &object) { object.AddComponent<Physics2D::Rigidbody2D>(); }));
    EXPECT_TRUE(noted([](GameObject &object) { object.AddComponent<Physics2D::BoxCollider2D>(); }));
    EXPECT_TRUE(noted([](GameObject &object) { object.AddComponent<Physics2D::SoftBody2D>(); }));
    EXPECT_FALSE(noted([](GameObject &object) { object.AddComponent<MeshRenderer>(); }));
}

#ifdef N2ENGINE_SCRIPTING_ENABLED
TEST(MeshPassLuaTest, AScriptChoosesTheBatchingAndReadsTheCounts)
{
    const SettingsGuard guard;
    MeshPass::SetBatching(MeshBatching::Runs);
    ASSERT_TRUE(Scripting::LuaRuntime::Instance().Initialize());
    sol::state &lua = Scripting::LuaRuntime::Instance().GetState();
    const sol::protected_function_result result = lua.safe_script(R"(
        assert(Graphics.GetMeshBatching() == 'runs')
        Graphics.SetMeshBatching('any')
        assert(Graphics.GetMeshBatching() == 'any')
        local ok, message = pcall(Graphics.SetMeshBatching, 'all')
        assert(not ok and string.find(message, 'expected "off", "runs" or "any", got "all"', 1, true), message)
        local stats = Graphics.GetFrameStats()
        for _, key in ipairs({'meshes', 'culledMeshes', 'meshBatches', 'batchedMeshes'}) do
            assert(stats[key] == 0, key)
        end
    )", sol::script_pass_on_error);
    if (!result.valid())
    {
        const sol::error error = result;
        FAIL() << error.what();
    }
    EXPECT_EQ(MeshPass::GetBatching(), MeshBatching::Any);
}
#endif

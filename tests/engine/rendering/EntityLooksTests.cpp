// Issue #563 (docs/entities.html#look): Scene::Render draws the entities that have a Look, those that look the same as instances
// of one mesh. What is asked of the renderer is recorded by a fake; the picture is compared with that of MeshRenderers on the
// headless software renderer.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>
#include <renderer/software/SoftwareRenderer.hpp>

#include "MeshTestSupport.hpp"
#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/io/AssetIds.hpp"
#include "engine/io/Resources.hpp"
#include "engine/rendering/EntityLooks.hpp"
#include "engine/rendering/MeshPass.hpp"
#include "engine/rendering/MeshRenderer.hpp"

using namespace N2Engine;
using namespace N2Engine::Rendering;
using ECS::Entity;
using ECS::EntityTemplate;
using ECS::Look;
using ECS::Position;
using Math::Vector3;

namespace
{
    class EntityLooksTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            camera.SetPerspective(60.0f, 1.0f, 0.1f, 100.0f); // at the origin, looking down -Z
        }
        void TearDown() override
        {
            for (const Math::UUID &uuid : registered)
            {
                IO::Resources::Instance().UnregisterAsset(uuid);
            }
        }

        /// A material that a Look can name
        Math::UUID NewMaterial(const AlphaMode mode = AlphaMode::Opaque, const Common::Color &color = Common::Color::White)
        {
            const auto material = Material::Create(ShadingModel::Lit);
            material->SetAlphaMode(mode);
            material->SetBaseColor(color);
            IO::Resources::Instance().RegisterAsset(material);
            registered.push_back(material->GetUUID());
            return material->GetUUID();
        }
        Entity Add(const Look &look, const Position &at) const
        {
            return scene->GetOrCreateEntities().Create(EntityTemplate().With(at).With(look));
        }
        void Render()
        {
            renderer.calls.clear();
            scene->Render(&renderer, camera);
        }
        [[nodiscard]] EntityLookStats Stats() const { return EntityLooks::GetFrameStats(&renderer); }

        const Math::UUID cube = Mesh::GetBuiltinUUID(BuiltinMesh::Cube);
        const Math::UUID sphere = Mesh::GetBuiltinUUID(BuiltinMesh::Sphere);
        std::vector<Math::UUID> registered;
        MeshTestSupport::InstancingRenderer renderer;
        Camera camera;
        std::unique_ptr<Scene> scene = Scene::Create("EntityLooks");
    };
}

TEST_F(EntityLooksTest, ThoseThatLookTheSameAreOneDraw)
{
    const Math::UUID red = NewMaterial();
    for (int i = 0; i < 1000; ++i)
    {
        const float x = static_cast<float>(i % 10);
        Add(i % 3 == 0 ? Look{.mesh = sphere} : i % 3 == 1 ? Look{.mesh = cube, .material = red} : Look{.mesh = cube}, {x, 0, -30});
    }
    // Another set of components, so other chunks, and the same look
    scene->GetEntities()->Create(EntityTemplate().With<Position>({0, 1, -30}).With(Look{.mesh = cube}).With<ECS::Tint>({1, 0, 0, 1}));
    Render();
    ASSERT_EQ(renderer.calls.size(), 3u);
    EXPECT_EQ(renderer.calls[0].copies, 334u) << "in the order the store has them";
    EXPECT_EQ(renderer.calls[1].copies, 333u);
    ASSERT_EQ(renderer.calls[2].copies, 334u);
    EXPECT_EQ(renderer.calls[1].mesh, renderer.calls[2].mesh);
    EXPECT_NE(renderer.calls[0].mesh, renderer.calls[1].mesh);
    EXPECT_EQ(renderer.calls[2].state, Renderer::Common::RenderState::Opaque());
    // Entities 2, 5, 8 ... and the tinted one last
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[0].model[3], 2.0f);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[1].model[3], 5.0f);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[333].model[7], 1.0f);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[333].color[1], 0.0f);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[332].color[1], 1.0f);
    EXPECT_EQ(Stats().entities, 1001u);
    EXPECT_EQ(Stats().batches, 3u);
    EXPECT_EQ(Stats().culled, 0u);
}

TEST_F(EntityLooksTest, WhatIsOutOfViewIsLeftOutAndWhatIsMirroredIsDrawnByItself)
{
    Add({.mesh = cube}, {0, 0, -10});
    Add({.mesh = cube}, {0, 0, 10}); // behind
    Add({.mesh = sphere}, {50, 0, -10});
    const Entity mirrored = Add({.mesh = cube}, {1, 0, -10});
    scene->GetEntities()->Set(mirrored, ECS::Scale{-1, 1, 1});
    Render();
    ASSERT_EQ(renderer.calls.size(), 2u);
    EXPECT_EQ(renderer.calls[0].copies, 1u);
    EXPECT_EQ(renderer.calls[0].state.cull, Renderer::Common::CullMode::Back);
    EXPECT_EQ(renderer.calls[1].copies, 1u);
    EXPECT_EQ(renderer.calls[1].state.cull, Renderer::Common::CullMode::Front);
    EXPECT_EQ(Stats().culled, 2u);
    EXPECT_EQ(Stats().batches, 1u) << "nothing is left of the sphere's";
}

TEST_F(EntityLooksTest, BlendedOnesAreDrawnBackToFrontAmongTheOthers)
{
    const Math::UUID glass = NewMaterial(AlphaMode::Blend);
    for (const float z : {-10.0f, -30.0f, -20.0f})
    {
        Add({.mesh = cube, .material = glass}, {0, 0, z}); // about 20 away
    }
    const auto addObject = [&](const float z)
    {
        const auto object = GameObject::Create("Glass");
        object->CreatePositionable();
        auto *mesh = object->AddComponent<MeshRenderer>();
        mesh->SetMesh(Mesh::GetBuiltin(BuiltinMesh::Sphere));
        mesh->SetMaterial(0, IO::Resources::Instance().GetAsset<Material>(glass));
        object->GetPositionable()->SetPosition(Vector3(0.0f, 0.0f, z));
        scene->AddRootGameObject(object);
    };
    addObject(-5.0f);
    addObject(-40.0f);
    Add({.mesh = sphere}, {0, 0, -5});
    Render();
    ASSERT_EQ(renderer.calls.size(), 4u);
    EXPECT_EQ(renderer.calls[0].copies, 1u) << "what is opaque comes first";
    EXPECT_EQ(renderer.calls[1].copies, 0u) << "the farther object";
    ASSERT_EQ(renderer.calls[2].copies, 3u);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[0].model[11], -30.0f);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[1].model[11], -20.0f);
    EXPECT_FLOAT_EQ(renderer.calls[2].instances[2].model[11], -10.0f);
    EXPECT_NE(renderer.calls[2].state.blend, renderer.calls[0].state.blend);
    EXPECT_EQ(renderer.calls[3].copies, 0u) << "the nearer object";
}

TEST_F(EntityLooksTest, AMissingAssetIsSaidOnceAndTheRestIsDrawn)
{
    const Math::UUID nobody = Math::UUID::Random();
    Add({.mesh = nobody}, {0, 0, -10});
    Add({}, {0, 0, -10});
    Add({.mesh = cube, .material = nobody}, {0, 0, -10});
    Add({.mesh = cube}, {std::numeric_limits<float>::quiet_NaN(), 0, -10});
    const MeshTestSupport::WarningCapture warnings;
    Render();
    Render();
    EXPECT_EQ(renderer.calls.size(), 1u) << "the cube, in white";
    std::size_t said = 0;
    for (const std::string &message : warnings.messages)
    {
        said += message.starts_with("Entities with a Look") ? 1 : 0;
    }
    EXPECT_EQ(said, 3u);
    EXPECT_TRUE(warnings.Mentions("there is no mesh " + nobody.ToString()));
    EXPECT_TRUE(warnings.Mentions("there is no material " + nobody.ToString()));
}

TEST_F(EntityLooksTest, TheSceneGivesUpWhatItDrewWith)
{
    const Entity one = Add({.mesh = cube}, {0, 0, -10});
    Render();
    const int made = renderer.GetCounts().createdMeshes;
    EXPECT_EQ(made, 1);
    Render();
    EXPECT_EQ(renderer.GetCounts().createdMeshes, made);
    scene->GetEntities()->Destroy(one);
    Render();
    EXPECT_TRUE(renderer.calls.empty());
    EXPECT_EQ(renderer.GetCounts().destroyedMeshes, 0) << "another may come";
    for (int i = 0; i < 200; ++i)
    {
        Add({.mesh = sphere}, {0, 0, -10});
        Render();
    }
    EXPECT_EQ(renderer.GetCounts().destroyedMeshes, 1) << "not used for long";
    scene->Clear();
    EXPECT_EQ(renderer.GetCounts().destroyedMeshes, renderer.GetCounts().createdMeshes);
    EXPECT_EQ(renderer.GetCounts().destroyedMaterials, renderer.GetCounts().createdMaterials);
}

TEST_F(EntityLooksTest, ThePictureIsThatOfMeshRenderers)
{
    const Math::UUID orange = NewMaterial(AlphaMode::Opaque, Common::Color{0.9f, 0.4f, 0.2f, 1.0f});
    const auto objects = Scene::Create("EntityLooksObjects");
    for (int i = 0; i < 60; ++i)
    {
        const BuiltinMesh mesh = i % 20 < 14 ? BuiltinMesh::Cube : BuiltinMesh::Sphere;
        const Vector3 at(static_cast<float>(i % 10) - 4.5f, static_cast<float>(i / 10) - 2.5f, -8.0f);
        const auto turned = Math::Quaternion::FromAxisAngle(Vector3(0.0f, 1.0f, 0.0f), static_cast<float>(i) * 0.3f);
        const float x = i % 7 == 0 ? -0.8f : 0.8f;

        const auto object = GameObject::Create("Mesh");
        object->CreatePositionable();
        auto *component = object->AddComponent<MeshRenderer>();
        component->SetMesh(Mesh::GetBuiltin(mesh));
        component->SetMaterial(0, i < 30 ? IO::Resources::Instance().GetAsset<Material>(orange) : nullptr);
        object->GetPositionable()->SetPosition(at);
        object->GetPositionable()->SetRotation(turned);
        object->GetPositionable()->SetScale(Vector3(x, 0.8f, 0.8f));
        objects->AddRootGameObject(object);

        const Entity entity = Add({.mesh = Mesh::GetBuiltinUUID(mesh), .material = i < 30 ? orange : Math::UUID::ZERO}, {at.x, at.y, at.z});
        scene->GetEntities()->Set(entity, ECS::Rotation{turned.GetX(), turned.GetY(), turned.GetZ(), turned.GetW()});
        scene->GetEntities()->Set(entity, ECS::Scale{x, 0.8f, 0.8f});
    }
    constexpr int Size = 128;
    const auto picture = [&](Scene &drawn)
    {
        Renderer::Software::SoftwareRenderer software;
        EXPECT_TRUE(software.Initialize(nullptr, Size, Size));
        software.Clear(0.0f, 0.0f, 0.0f, 1.0f);
        software.BeginFrame();
        software.SetViewProjection(camera.GetViewMatrix().Data(), camera.GetProjectionMatrix().Data());
        software.UpdateSceneLighting(scene->CollectLighting(), camera.GetPosition());
        drawn.Render(&software, camera);
        software.EndFrame();
        software.Present();
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(Size) * Size * 4);
        software.ReadFramebuffer(rgba.data(), Size, Size);
        software.Shutdown();
        return rgba;
    };
    const auto expected = picture(*objects);
    const auto got = picture(*scene);
    ASSERT_EQ(got.size(), expected.size());
    std::size_t coloured = 0;
    std::size_t different = 0;
    for (std::size_t i = 0; i < expected.size(); i += 4)
    {
        coloured += expected[i] != 0 || expected[i + 1] != 0 || expected[i + 2] != 0;
        int most = 0;
        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            most = std::max(most, std::abs(int{expected[i + channel]} - int{got[i + channel]}));
        }
        different += most > 2;
    }
    EXPECT_GT(coloured, 1000u) << "there is something to compare";
    EXPECT_LT(different, coloured / 100) << "but for rounding at an edge";
}

TEST(AssetIdsTest, TextNamesAnAssetAndBack)
{
    using IO::AssetIdFromText;
    using IO::AssetIdToText;
    EXPECT_EQ(AssetIdFromText(""), Math::UUID::ZERO);
    EXPECT_EQ(AssetIdToText(Math::UUID::ZERO), "");
    EXPECT_EQ(AssetIdFromText("Cube"), Mesh::GetBuiltinUUID(BuiltinMesh::Cube));
    EXPECT_EQ(AssetIdToText(Mesh::GetBuiltinUUID(BuiltinMesh::Sphere)), "Sphere");
    const Math::UUID any = Math::UUID::Random();
    EXPECT_EQ(AssetIdFromText(any.ToString()), any);
    EXPECT_EQ(AssetIdToText(any), any.ToString());
    EXPECT_EQ(AssetIdFromText("res://no-such-file.mat"), std::nullopt);
}

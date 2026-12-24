// Issue #563: the Crowd component (docs/entities.html#crowd): the entities it makes, and the quads it draws them with.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/RenderCamera.hpp"

#include "RecordingRenderer.hpp"

using namespace N2Engine;
using Rendering::Crowd;
using RenderTests::RecordingRenderer;

namespace
{
    struct InScene
    {
        std::unique_ptr<Scene> scene = Scene::Create("CrowdScene");
        GameObject::Ptr object = GameObject::Create("Crowd");
        Crowd *crowd = object->AddComponent<Crowd>();

        explicit InScene(const int start = 0) { crowd->SetStartCount(start); }
        void Start()
        {
            scene->AddRootGameObject(object);
            scene->ProcessAttachQueue();
        }
        [[nodiscard]] ECS::Entities &Store() const { return scene->GetOrCreateEntities(); }
        [[nodiscard]] std::vector<ECS::Position> Positions() const
        {
            std::vector<ECS::Position> all;
            for (const ECS::ChunkView &chunk : Store().Chunks(std::array{ECS::IdOf<ECS::Position>()}))
            {
                const auto positions = chunk.Read<ECS::Position>();
                all.insert(all.end(), positions.begin(), positions.end());
            }
            return all;
        }
    };

    std::span<const std::byte> Bytes(const auto &value) { return std::as_bytes(std::span(&value, 1)); }
}

TEST(CrowdTest, SpawnsItsStartCountInItsBox)
{
    InScene s(500);
    s.object->GetPositionable()->SetPosition({100.0f, 0.0f, 0.0f});
    s.crowd->SetArea({2.0f, 1.0f, 0.0f});
    s.crowd->SetVelocity({0.0f, 3.0f, 0.0f});
    s.Start();
    ASSERT_EQ(s.crowd->GetCount(), 500u);
    float low = 1000.0f;
    float high = 0.0f;
    for (const ECS::Position &p : s.Positions())
    {
        EXPECT_NEAR(p.x, 100.0f, 2.0f);
        EXPECT_NEAR(p.y, 0.0f, 1.0f);
        EXPECT_EQ(p.z, 0.0f);
        low = std::min(low, p.x);
        high = std::max(high, p.x);
    }
    EXPECT_LT(low, 98.2f) << "spread over the whole box";
    EXPECT_GT(high, 101.8f);
    EXPECT_EQ(s.Store().CountWith(std::array{ECS::IdOf<ECS::Lifetime>()}), 0u);
}

TEST(CrowdTest, TheSameSettingsGiveTheSameCrowd)
{
    const auto places = [](const int seed)
    {
        InScene s(50);
        s.crowd->SetSeed(seed);
        s.Start();
        s.crowd->Spawn(50);
        std::vector<float> all;
        for (const ECS::Position &p : s.Positions())
        {
            all.insert(all.end(), {p.x, p.y, p.z});
        }
        return all;
    };
    EXPECT_EQ(places(7), places(7));
    EXPECT_NE(places(7), places(8));
}

TEST(CrowdTest, SpawnStopsAtMaxCountAndClearMakesRoom)
{
    InScene s;
    EXPECT_EQ(s.crowd->Spawn(5), 0u) << "in no scene";
    s.crowd->SetMaxCount(10);
    s.Start();
    EXPECT_EQ(s.crowd->GetCount(), 0u);
    std::vector<ECS::Entity> made;
    EXPECT_EQ(s.crowd->Spawn(7, Math::Vector3(1.0f, 2.0f, 3.0f), &made), 7u);
    EXPECT_EQ(made.size(), 7u);
    EXPECT_EQ(s.crowd->Spawn(7), 3u);
    EXPECT_EQ(s.crowd->Spawn(7), 0u);
    EXPECT_EQ(s.crowd->Spawn(-1), 0u);
    s.Store().Create(ECS::EntityTemplate().With<ECS::Position>());
    s.crowd->Clear();
    EXPECT_EQ(s.crowd->GetCount(), 0u);
    EXPECT_EQ(s.Store().Count(), 1u) << "another's entity stays";
    EXPECT_EQ(s.crowd->Spawn(7), 7u);
}

TEST(CrowdTest, ItsEntitiesEndWithIt)
{
    InScene s(20);
    s.Start();
    EXPECT_EQ(s.Store().Count(), 20u);
    s.scene->DestroyGameObject(s.object);
    s.scene->ProcessDestroyed();
    EXPECT_EQ(s.Store().Count(), 0u);
}

TEST(CrowdTest, ExtraComponentsComeFromNamesAndSetComponent)
{
    InScene s;
    s.crowd->SetComponents(" Scale, Tint ,,CrowdTest.Nobody");
    s.crowd->SetLifetime(4.0f);
    const ECS::Tint red{1.0f, 0.0f, 0.0f, 1.0f};
    s.crowd->SetComponent(ECS::IdOf<ECS::Tint>(), Bytes(red));
    s.Start();
    std::vector<ECS::Entity> made;
    ASSERT_EQ(s.crowd->Spawn(1, {}, &made), 1u) << "an unknown name is a warning";
    EXPECT_EQ(s.Store().Get<ECS::Scale>(made[0])->x, 1.0f);
    EXPECT_EQ(s.Store().Get<ECS::Tint>(made[0])->g, 0.0f);
    EXPECT_EQ(s.Store().Get<ECS::Lifetime>(made[0])->seconds, 4.0f);

    EXPECT_THROW(s.crowd->SetComponent(ECS::IdOf<ECS::Position>(), Bytes(ECS::Position{})), std::invalid_argument);
    EXPECT_THROW(s.crowd->SetComponent(ECS::IdOf<ECS::Tint>(), Bytes(1.0f)), std::invalid_argument);
}

TEST(CrowdTest, FieldsAreSavedAndRead)
{
    InScene s;
    s.crowd->SetComponents("Tint");
    s.crowd->SetFacing(Rendering::CrowdFacing::Ground);
    s.crowd->SetBlendMode(Rendering::CrowdBlend::Additive);
    s.crowd->SetMaxCount(77);
    const nlohmann::json saved = s.crowd->Serialize();
    InScene other;
    other.crowd->Deserialize(saved, nullptr);
    EXPECT_EQ(other.crowd->GetComponents(), "Tint");
    EXPECT_EQ(other.crowd->GetFacing(), Rendering::CrowdFacing::Ground);
    EXPECT_EQ(other.crowd->GetBlendMode(), Rendering::CrowdBlend::Additive);
    EXPECT_EQ(other.crowd->GetMaxCount(), 77);
}

TEST(CrowdTest, OneQuadAnEntityFacingAsAsked)
{
    InScene s;
    s.crowd->SetArea({0.0f, 0.0f, 0.0f});
    s.crowd->SetSize({2.0f, 4.0f});
    s.crowd->SetColor({0.5f, 1.0f, 1.0f, 1.0f});
    s.crowd->SetComponent(ECS::IdOf<ECS::Scale>(), Bytes(ECS::Scale{3.0f, 1.0f, 1.0f}));
    s.crowd->SetComponent(ECS::IdOf<ECS::Tint>(), Bytes(ECS::Tint{0.5f, 1.0f, 1.0f, 1.0f}));
    s.Start();
    s.crowd->Spawn(1, Math::Vector3(10.0f, 0.0f, 0.0f));

    Renderer::Common::MeshData mesh;
    // A camera that looks along +X and a little down
    Rendering::CameraBasis camera;
    camera.right = Math::Vector3(0.0f, 0.0f, 1.0f);
    camera.up = Math::Vector3(0.6f, 0.8f, 0.0f);
    camera.forward = Math::Vector3(0.8f, -0.6f, 0.0f);

    const auto expectCorner = [&mesh](const std::size_t i, const float x, const float y, const float z)
    {
        EXPECT_NEAR(mesh.vertices[i].position[0], x, 1e-5f) << i;
        EXPECT_NEAR(mesh.vertices[i].position[1], y, 1e-5f) << i;
        EXPECT_NEAR(mesh.vertices[i].position[2], z, 1e-5f) << i;
    };
    s.crowd->BuildQuads(mesh, camera);
    ASSERT_EQ(mesh.vertices.size(), 4u);
    EXPECT_EQ(mesh.indices, (std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3}));
    expectCorner(0, 10.0f - 1.2f, -1.6f, -3.0f);
    expectCorner(2, 10.0f + 1.2f, 1.6f, 3.0f);
    EXPECT_FLOAT_EQ(mesh.vertices[0].color[0], 0.25f);
    EXPECT_FLOAT_EQ(mesh.vertices[2].texCoord[1], 1.0f);

    s.crowd->SetFacing(Rendering::CrowdFacing::Upright);
    s.crowd->BuildQuads(mesh, camera);
    expectCorner(0, 10.0f, -2.0f, -3.0f);
    expectCorner(2, 10.0f, 2.0f, 3.0f);

    s.crowd->SetFacing(Rendering::CrowdFacing::Ground);
    s.crowd->BuildQuads(mesh, camera);
    expectCorner(0, 7.0f, 0.0f, 2.0f);
    expectCorner(2, 13.0f, 0.0f, -2.0f);
    const auto bounds = s.crowd->GetWorldBounds();
    ASSERT_TRUE(bounds.has_value());
    EXPECT_FLOAT_EQ(bounds->min.x, 7.0f);
    EXPECT_FLOAT_EQ(bounds->max.z, 2.0f);
}

TEST(CrowdTest, AnEntityNowhereIsNotDrawnAndSpoilsNothing)
{
    InScene s;
    s.crowd->SetArea({0.0f, 0.0f, 0.0f});
    s.Start();
    std::vector<ECS::Entity> made;
    s.crowd->Spawn(2, Math::Vector3(5.0f, 0.0f, 0.0f), &made);
    s.Store().Get<ECS::Position>(made[0])->x = std::numeric_limits<float>::quiet_NaN();
    Renderer::Common::MeshData mesh;
    s.crowd->BuildQuads(mesh, {});
    ASSERT_EQ(mesh.vertices.size(), 8u);
    for (std::size_t i = 0; i < 4; ++i)
    {
        EXPECT_EQ(mesh.vertices[i].position[0], 0.0f);
    }
    ASSERT_TRUE(s.crowd->GetWorldBounds().has_value());
    EXPECT_FLOAT_EQ(s.crowd->GetWorldBounds()->min.x, 4.5f);
}

TEST(CrowdTest, DrawsOneMeshUpdatedInPlace)
{
    RecordingRenderer renderer;
    InScene s(100);
    s.crowd->Render(&renderer);
    EXPECT_TRUE(renderer.draws.empty()) << "nothing before it starts";
    s.Start();
    EXPECT_EQ(s.crowd->GetRenderQueue().queue, RenderQueue::Opaque);
    s.crowd->Render(&renderer);
    ASSERT_EQ(renderer.draws.size(), 1u);
    EXPECT_EQ(renderer.draws[0].vertexCount, 400u);
    EXPECT_TRUE(renderer.draws[0].state.depthWrite);
    EXPECT_FALSE(renderer.draws[0].state.blend);

    s.crowd->Spawn(28);
    s.crowd->SetBlendMode(Rendering::CrowdBlend::Additive);
    EXPECT_EQ(s.crowd->GetRenderQueue().queue, RenderQueue::Transparent);
    s.crowd->Render(&renderer);
    ASSERT_EQ(renderer.draws.size(), 2u);
    EXPECT_EQ(renderer.draws[1].vertexCount, 512u);
    EXPECT_TRUE(renderer.draws[1].state.additive);
    EXPECT_EQ(renderer.createMeshCalls, 1);
    EXPECT_EQ(renderer.updateMeshCalls, 1);
    EXPECT_EQ(renderer.createMaterialCalls, 1);

    s.crowd->Clear();
    s.crowd->Render(&renderer);
    EXPECT_EQ(renderer.draws.size(), 2u);
    EXPECT_FALSE(s.crowd->GetWorldBounds().has_value());

    s.crowd->CleanupRenderResources(&renderer);
    EXPECT_TRUE(renderer.meshes.empty());
    EXPECT_TRUE(renderer.materials.empty());
}

TEST(CrowdTest, MakesTheMeshAgainWhereTheRendererCannotUpdateIt)
{
    RecordingRenderer renderer;
    renderer.supportsUpdateMesh = false;
    InScene s(3);
    s.Start();
    s.crowd->Render(&renderer);
    s.crowd->Render(&renderer);
    EXPECT_EQ(renderer.draws.size(), 2u);
    EXPECT_EQ(renderer.createMeshCalls, 2);
    EXPECT_EQ(renderer.meshes.size(), 1u);
    renderer.hasUnlitShader = false;
    s.crowd->Render(&renderer);
    EXPECT_EQ(renderer.draws.size(), 2u);
    s.crowd->CleanupRenderResources(&renderer);
}

namespace
{
    std::shared_ptr<Rendering::Material> Unlit(const Rendering::AlphaMode alpha = Rendering::AlphaMode::Opaque)
    {
        const auto material = Rendering::Material::Create(Rendering::ShadingModel::Unlit);
        material->SetAlphaMode(alpha);
        return material;
    }

    /// Where an instance puts a point of its mesh
    Math::Vector3 Placed(const Renderer::Common::MeshInstance &instance, const Math::Vector3 &p)
    {
        const float *m = instance.model;
        return {m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
                m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]};
    }

    void ExpectAt(const Math::Vector3 &p, const float x, const float y, const float z)
    {
        EXPECT_NEAR(p.x, x, 1e-5f);
        EXPECT_NEAR(p.y, y, 1e-5f);
        EXPECT_NEAR(p.z, z, 1e-5f);
    }
}

TEST(CrowdTest, AMeshIsPlacedByPositionRotationScaleAndTint)
{
    InScene s;
    s.crowd->SetArea({0.0f, 0.0f, 0.0f});
    s.crowd->SetMesh(Rendering::Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube)); // from -0.5 to 0.5
    s.crowd->SetComponent(ECS::IdOf<ECS::Scale>(), Bytes(ECS::Scale{2.0f, 4.0f, 6.0f}));
    s.crowd->SetComponent(ECS::IdOf<ECS::Tint>(), Bytes(ECS::Tint{0.5f, 0.25f, 1.0f, 1.0f}));
    // A quarter turn about +Y (+Z goes to +X), of a length that is not 1, as systems let it become
    const ECS::Rotation quarter{0.0f, 1.0f, 0.0f, 1.0f};
    s.crowd->SetComponent(ECS::IdOf<ECS::Rotation>(), Bytes(quarter));
    s.Start();
    s.crowd->Spawn(1, Math::Vector3(10.0f, 0.0f, 0.0f));

    std::vector<Renderer::Common::MeshInstance> instances;
    EXPECT_EQ(s.crowd->BuildInstances(instances), 1u);
    ASSERT_EQ(instances.size(), 1u);
    ExpectAt(Placed(instances[0], {0.0f, 0.0f, 0.5f}), 13.0f, 0.0f, 0.0f);
    ExpectAt(Placed(instances[0], {0.0f, 0.5f, 0.0f}), 10.0f, 2.0f, 0.0f);
    ExpectAt(Placed(instances[0], {0.5f, 0.0f, 0.0f}), 10.0f, 0.0f, -1.0f);
    EXPECT_EQ(instances[0].color[0], 0.5f);
    EXPECT_EQ(instances[0].color[1], 0.25f);
    const auto bounds = s.crowd->GetWorldBounds();
    ASSERT_TRUE(bounds.has_value());
    ExpectAt(bounds->min, 7.0f, -2.0f, -1.0f);
    ExpectAt(bounds->max, 13.0f, 2.0f, 1.0f);
}

TEST(CrowdTest, AMeshCanFaceTheWayItMoves)
{
    struct Case
    {
        Math::Vector3 velocity, front;
    };
    for (const auto &[velocity, front] : {Case{{0, 0, 2}, {0, 0, 1}}, Case{{3, 0, 0}, {1, 0, 0}}, Case{{-3, 5, 0}, {-1, 0, 0}},
                                          Case{{0, 0, -1}, {0, 0, -1}}, Case{{-1, 0, -1}, {-0.70710678f, 0, -0.70710678f}},
                                          Case{{0, 4, 0}, {0, 0, 1}}})
    {
        InScene s;
        s.crowd->SetArea({0.0f, 0.0f, 0.0f});
        s.crowd->SetVelocity(velocity);
        s.crowd->SetMesh(Rendering::Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube));
        s.Start();
        s.crowd->Spawn(1);
        std::vector<Renderer::Common::MeshInstance> instances;
        s.crowd->BuildInstances(instances);
        ASSERT_EQ(instances.size(), 1u);
        ExpectAt(Placed(instances[0], {0.0f, 0.0f, 1.0f}), 0.0f, 0.0f, 1.0f);
        s.crowd->SetFaceVelocity(true);
        s.crowd->BuildInstances(instances);
        ExpectAt(Placed(instances[0], {0.0f, 0.0f, 1.0f}), front.x, front.y, front.z);
        ExpectAt(Placed(instances[0], {0.0f, 1.0f, 0.0f}), 0.0f, 1.0f, 0.0f);
    }
}

TEST(CrowdTest, AMeshIsOneInstancedDrawAndTheMirroredOnesAnother)
{
    RecordingRenderer renderer;
    InScene s(300);
    s.crowd->SetMesh(Rendering::Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube));
    s.crowd->SetMaterial(0, Unlit());
    s.crowd->SetComponent(ECS::IdOf<ECS::Scale>(), Bytes(ECS::Scale{}));
    s.Start();
    EXPECT_EQ(s.crowd->GetRenderQueue().queue, RenderQueue::Opaque);
    s.crowd->Render(&renderer);
    ASSERT_EQ(renderer.draws.size(), 1u);
    EXPECT_EQ(renderer.draws[0].instances.size(), 300u);
    EXPECT_EQ(renderer.draws[0].range.first, 0u);
    EXPECT_EQ(renderer.draws[0].range.count, 36u);

    // Two that mirror, and one that is nowhere: neither spoils the others
    std::vector<ECS::Entity> made;
    s.crowd->Spawn(3, std::nullopt, &made);
    s.Store().Get<ECS::Scale>(made[0])->x = -1.0f;
    s.Store().Get<ECS::Scale>(made[1])->z = -1.0f;
    s.Store().Get<ECS::Position>(made[2])->x = std::numeric_limits<float>::quiet_NaN();
    s.crowd->Render(&renderer);
    ASSERT_EQ(renderer.draws.size(), 3u);
    EXPECT_EQ(renderer.draws[1].instances.size(), 301u);
    EXPECT_EQ(renderer.draws[2].instances.size(), 2u);
    EXPECT_NE(renderer.draws[1].state.cull, renderer.draws[2].state.cull);
    for (const auto &draw : renderer.draws)
    {
        for (const auto &instance : draw.instances)
        {
            EXPECT_TRUE(std::isfinite(instance.model[3]));
        }
    }
    EXPECT_TRUE(std::isfinite(s.crowd->GetWorldBounds()->min.x));
    EXPECT_EQ(renderer.createMeshCalls, 1);
    EXPECT_EQ(renderer.createMaterialCalls, 1);

    s.crowd->CleanupRenderResources(&renderer);
    EXPECT_TRUE(renderer.meshes.empty());
    EXPECT_TRUE(renderer.materials.empty());
}

TEST(CrowdTest, AMeshDrawsInTheQueueOfItsMaterial)
{
    RecordingRenderer renderer;
    InScene s(3);
    s.crowd->SetMesh(Rendering::Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube));
    s.crowd->SetMaterial(0, Unlit(Rendering::AlphaMode::Blend));
    s.crowd->SetSortingOrder(4);
    s.Start();
    EXPECT_EQ(s.crowd->GetRenderQueue().queue, RenderQueue::Transparent);
    EXPECT_EQ(s.crowd->GetRenderQueue().sortKey, 4);
    EXPECT_FALSE(s.crowd->DrawsInQueue(RenderQueue::Opaque));
    s.crowd->Render(&renderer);
    ASSERT_EQ(renderer.draws.size(), 1u);
    EXPECT_TRUE(renderer.draws[0].state.blend);

    // Back to sprites
    s.crowd->SetMesh(nullptr);
    EXPECT_TRUE(s.crowd->DrawsInQueue(RenderQueue::Opaque));
    s.crowd->Render(&renderer);
    ASSERT_EQ(renderer.draws.size(), 2u);
    EXPECT_TRUE(renderer.draws[1].instances.empty());
    EXPECT_EQ(renderer.draws[1].vertexCount, 12u);
    s.crowd->CleanupRenderResources(&renderer);
    EXPECT_TRUE(renderer.meshes.empty());
}

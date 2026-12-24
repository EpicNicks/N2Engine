// Issue #563 (docs/entities.html#sprite): Scene::Render draws the entities that have a Sprite among the other sprites of the scene,
// those with one texture as one draw. The picture is compared with that of Sprite2D objects on the headless software renderer.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <renderer/common/TextureOptions.hpp>
#include <renderer/software/SoftwareRenderer.hpp>

#include "MeshTestSupport.hpp"
#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/io/Resources.hpp"
#include "engine/rendering/EntitySprites.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/SpriteBatcher.hpp"
#include "engine/rendering/Texture.hpp"

using namespace N2Engine;
using namespace N2Engine::Rendering;
using ECS::Entity;
using ECS::EntityTemplate;
using ECS::Position;
using ECS::Sprite;
using ECS::Tint;
using Math::Vector2;
using Math::Vector3;

namespace
{
    class EntitySpritesTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            camera.SetOrthographic(-4.0f, 4.0f, -4.0f, 4.0f, 0.1f, 100.0f);
            camera.SetPosition(Vector3(0.0f, 0.0f, 10.0f));
        }
        void TearDown() override
        {
            for (const auto &texture : textures)
            {
                IO::Resources::Instance().UnregisterAsset(texture->GetUUID());
            }
        }
        /// A 2 x 2 picture that a Sprite can name: two opaque corners and two clear ones
        std::shared_ptr<Texture> NewTexture()
        {
            Renderer::Common::TextureOptions options;
            options.filter = Renderer::Common::TextureFilter::Nearest;
            options.mipmaps = false;
            const std::vector<std::uint8_t> pixels = {255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 255, 128, 0, 255};
            const auto texture = Texture::Create(2, 2, pixels, options);
            IO::Resources::Instance().RegisterAsset(texture);
            textures.push_back(texture);
            return texture;
        }
        Entity Add(const Sprite &sprite, const Position &at, const Tint &tint = {}) const
        {
            return scene->GetOrCreateEntities().Create(EntityTemplate().With(at).With(sprite).With(tint));
        }
        Sprite2D *AddObject(Scene &to, const Vector3 &at, const int order) const
        {
            const auto object = GameObject::Create("Sprite");
            object->CreatePositionable();
            object->GetPositionable()->SetPosition(at);
            auto *const sprite = object->AddComponent<Sprite2D>();
            sprite->SetSortingOrder(order);
            to.AddRootGameObject(object);
            return sprite;
        }
        void Render()
        {
            renderer.draws.clear();
            scene->Render(&renderer, camera);
        }
        /// How many vertices the mesh of a draw has: 4 for each rectangle of entities
        [[nodiscard]] std::size_t VerticesOf(const std::size_t draw) const
        {
            return static_cast<const Renderer::Software::SWMesh *>(renderer.draws.at(draw).mesh)->vertices.size();
        }
        [[nodiscard]] const std::vector<Renderer::Common::Vertex> &Vertices(const std::size_t draw) const
        {
            return static_cast<const Renderer::Software::SWMesh *>(renderer.draws.at(draw).mesh)->vertices;
        }

        std::vector<std::shared_ptr<Texture>> textures;
        MeshTestSupport::RecordingMeshRenderer renderer;
        Camera camera;
        std::unique_ptr<Scene> scene = Scene::Create("EntitySprites");
    };
}

TEST_F(EntitySpritesTest, ThoseWithOneTextureAreOneDraw)
{
    const auto one = NewTexture();
    const auto other = NewTexture();
    for (int i = 0; i < 900; ++i)
    {
        const float x = static_cast<float>(i % 30) * 0.1f;
        Add({.texture = (i % 3 == 0 ? one : other)->GetUUID(), .size = {0.1f, 0.1f}}, {x, 0, 0}, {x, 1, 1, 1});
    }
    // Another set of components, so other chunks, and the same picture
    scene->GetEntities()->Create(EntityTemplate().With<Position>({0, 1, 0}).With(Sprite{.texture = one->GetUUID()}));
    Render();
    ASSERT_EQ(renderer.draws.size(), 2u);
    EXPECT_EQ(VerticesOf(0), 301u * 4);
    EXPECT_EQ(VerticesOf(1), 600u * 4);
    EXPECT_FLOAT_EQ(Vertices(0)[4].color[0], 0.3f) << "the fourth entity's tint";
    const SpriteBatchStats stats = SpriteBatcher::GetFrameStats(&renderer);
    EXPECT_EQ(stats.sprites, 901u);
    EXPECT_EQ(stats.drawCalls, 2u);
    EXPECT_EQ(stats.batchedSprites, 901u);
    EXPECT_EQ(EntitySprites::GetFrameStats(&renderer).drawn, 901u);
    EXPECT_EQ(EntitySprites::GetFrameStats(&renderer).culled, 0u);

    // The meshes are kept, and written again
    const int made = renderer.GetCounts().createdMeshes;
    Render();
    EXPECT_EQ(renderer.GetCounts().createdMeshes, made);
    scene.reset();
    EXPECT_EQ(renderer.GetCounts().destroyedMeshes, made);
}

TEST_F(EntitySpritesTest, TheOrderIsThatOfTheWholeScene)
{
    const auto texture = NewTexture();
    AddObject(*scene, {0, 0, 0}, 1);
    AddObject(*scene, {0, 0, 0}, 5);
    Add({.sortingOrder = 7}, {0, 0, 0});
    Add({.texture = texture->GetUUID(), .sortingOrder = 1}, {0, 0, 0});
    Add({.sortingOrder = -3}, {1, 0, 0});
    Add({.sortingOrder = 0}, {2, 0, 0});
    Render();
    ASSERT_EQ(renderer.draws.size(), 5u);
    EXPECT_EQ(VerticesOf(0), 8u) << "-3 and 0, in one draw though their orders differ";
    EXPECT_FLOAT_EQ(Vertices(0)[0].position[0], 0.5f) << "-3 is at x = 1";
    EXPECT_NE(VerticesOf(1), 4u) << "the object with order 1 comes before the entity with order 1";
    EXPECT_EQ(VerticesOf(2), 4u);
    EXPECT_FLOAT_EQ(Vertices(2)[2].texCoord[0], 1.0f);
    EXPECT_NE(VerticesOf(3), 4u) << "the object with order 5";
    EXPECT_EQ(VerticesOf(4), 4u);
}

TEST_F(EntitySpritesTest, WithinAnOrderTheFarthestComesFirst)
{
    camera.SetPerspective(60.0f, 1.0f, 0.1f, 100.0f);
    for (const float z : {-5.0f, -30.0f, 2.0f, -20.0f})
    {
        Add({}, {0, 0, z}); // the camera is at z = 10
    }
    AddObject(*scene, {0, 0, -25}, 0);
    Render();
    ASSERT_EQ(renderer.draws.size(), 3u);
    ASSERT_EQ(VerticesOf(0), 4u);
    EXPECT_FLOAT_EQ(Vertices(0)[0].position[2], -30.0f);
    ASSERT_EQ(VerticesOf(2), 12u);
    EXPECT_FLOAT_EQ(Vertices(2)[0].position[2], -20.0f);
    EXPECT_FLOAT_EQ(Vertices(2)[4].position[2], -5.0f);
    EXPECT_FLOAT_EQ(Vertices(2)[8].position[2], 2.0f);
}

TEST_F(EntitySpritesTest, WhatCannotBeSeenIsLeftOut)
{
    Add({}, {0, 0, 0});
    Add({}, {4.4f, 0, 0}); // reaches into the view
    Add({}, {4.6f, 0, 0});
    Add({.pivot = {1, 0.5f}}, {4.6f, 0, 0}); // hangs to the left of its position
    Add({}, {0, 0, 20});                     // behind the camera
    Add({}, {std::numeric_limits<float>::quiet_NaN(), 0, 0});
    Add({.size = {std::numeric_limits<float>::infinity(), 1}}, {0, 0, 0});
    Render();
    ASSERT_EQ(renderer.draws.size(), 1u);
    EXPECT_EQ(VerticesOf(0), 3u * 4);
    EXPECT_EQ(EntitySprites::GetFrameStats(&renderer).culled, 2u);
    for (const auto &vertex : Vertices(0))
    {
        EXPECT_TRUE(std::ranges::all_of(vertex.position, [](const float number) { return std::abs(number) < 100.0f; }));
    }
}

TEST_F(EntitySpritesTest, AMissingTextureIsSaidOnceAndDrawnPlain)
{
    const Math::UUID nobody = Math::UUID::Random();
    Add({.texture = nobody}, {0, 0, 0});
    const MeshTestSupport::WarningCapture warnings;
    Render();
    Render();
    EXPECT_EQ(renderer.draws.size(), 1u);
    EXPECT_TRUE(warnings.Mentions("there is no texture " + nobody.ToString()));
    EXPECT_EQ(std::ranges::count_if(warnings.messages, [](const std::string &m) { return m.starts_with("Entities with a Sprite"); }), 1);
}

TEST_F(EntitySpritesTest, MoreThanABatchHoldsAreSeveral)
{
    scene->GetOrCreateEntities().Create(EntityTemplate().With<Position>().With(Sprite{}), 20000);
    scene->GetEntities()->Create(EntityTemplate().With<Position>().With(Sprite{.sortingOrder = 1, .circle = true}), 100);
    Render();
    ASSERT_EQ(renderer.draws.size(), 2u);
    EXPECT_EQ(VerticesOf(0), SpriteBatcher::MaxBatchVertices);
    EXPECT_EQ(VerticesOf(1), (20000u - SpriteBatcher::MaxBatchVertices / 4) * 4 + 100u * 32);
    const auto *const last = static_cast<const Renderer::Software::SWMesh *>(renderer.draws[1].mesh);
    EXPECT_EQ(last->indices.size(), (20000u - SpriteBatcher::MaxBatchVertices / 4) * 6 + 100u * 90);
    EXPECT_EQ(*std::ranges::max_element(last->indices), last->vertices.size() - 1);
}

TEST_F(EntitySpritesTest, ThePictureIsThatOfSprite2Ds)
{
    const auto texture = NewTexture();
    const auto objects = Scene::Create("EntitySpritesObjects");
    for (int i = 0; i < 100; ++i)
    {
        const Vector3 at(-3.5f + static_cast<float>(i % 10) * 0.75f, -3.5f + static_cast<float>(i / 10) * 0.75f, 0.0f);
        const auto turned = Math::Quaternion::FromAxisAngle(Vector3(0, 0, 1), i % 4 == 0 ? 0.5f : 0.0f);
        const Tint tint{i % 2 == 0 ? 1.0f : 0.25f, 0.75f, i % 5 == 0 ? 0.0f : 1.0f, i % 7 == 0 ? 0.5f : 1.0f};
        const Sprite sprite{.texture = i % 3 == 0 ? texture->GetUUID() : Math::UUID::ZERO,
                            .size = {0.8125f, 0.5625f},
                            .pivot = {i % 6 == 0 ? 0.0f : 0.5f, 0.5f},
                            .regionOffset = {i % 9 == 0 ? 0.5f : 0.0f, 0.0f},
                            .regionSize = {i % 9 == 0 ? 0.5f : 1.0f, 1.0f},
                            .sortingOrder = i * 7 % 100,
                            .flipX = i % 6 < 2,
                            .flipY = i % 12 == 3,
                            .additive = i % 11 == 0,
                            .circle = i % 3 == 1};
        const Entity entity = Add(sprite, {at.x, at.y, at.z}, tint);
        scene->GetEntities()->Set(entity, ECS::Rotation{turned.GetX(), turned.GetY(), turned.GetZ(), turned.GetW()});

        Sprite2D *const same = AddObject(*objects, at, sprite.sortingOrder);
        same->GetGameObject().GetPositionable()->SetRotation(turned);
        same->SetTexture(i % 3 == 0 ? texture : nullptr);
        same->SetShape(sprite.circle ? Shape2D::Circle : Shape2D::Rect);
        same->SetSize(Vector2(sprite.size.x, sprite.size.y));
        same->SetPivot(Vector2(sprite.pivot.x, sprite.pivot.y));
        same->SetRegion(Vector2(sprite.regionOffset.x, sprite.regionOffset.y), Vector2(sprite.regionSize.x, sprite.regionSize.y));
        same->SetFlipX(sprite.flipX);
        same->SetFlipY(sprite.flipY);
        same->SetBlendMode(sprite.additive ? SpriteBlend::Additive : SpriteBlend::Alpha);
        same->SetColor(Common::Color{tint.r, tint.g, tint.b, tint.a});
    }
    constexpr int Size = 256;
    const auto picture = [&](Scene &drawn)
    {
        Renderer::Software::SoftwareRenderer software;
        EXPECT_TRUE(software.Initialize(nullptr, Size, Size));
        software.Clear(0.0f, 0.0f, 0.0f, 1.0f);
        software.BeginFrame();
        software.SetViewProjection(camera.GetViewMatrix().Data(), camera.GetProjectionMatrix().Data());
        software.UpdateSceneLighting(drawn.CollectLighting(), camera.GetPosition());
        drawn.Render(&software, camera);
        software.EndFrame();
        software.Present();
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(Size) * Size * 4);
        software.ReadFramebuffer(rgba.data(), Size, Size);
        drawn.Clear();
        software.Shutdown();
        return rgba;
    };
    const auto expected = picture(*objects);
    const auto got = picture(*scene);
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
    EXPECT_GT(coloured, 10000u) << "there is something to compare";
    EXPECT_LT(different, coloured / 100) << "but for rounding at an edge";
}

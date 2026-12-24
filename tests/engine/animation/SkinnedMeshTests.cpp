#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/IRenderable.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/AnimationClip.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/animation/SkinnedMesh.hpp"
#include "engine/animation/Skinning.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/Model.hpp"
#include "engine/sceneManagement/Scene.hpp"

#include "../rendering/MeshTestSupport.hpp"
#include "../rendering/RecordingRenderer.hpp"
#include "GltfTestBuilder.hpp"

// SkinnedMesh (docs/animation.html#skinning): the arithmetic, which bones it finds, when it bends the mesh, and what the
// MeshRenderer draws then. The bench at the end prints "[BENCH] kind=skinning" lines for scripts/physics-bench-summary.py.

using namespace N2Engine;
using Animation::Animator;
using Animation::JointMatrix;
using Animation::NodeTree;
using Animation::Skin;
using Animation::SkinnedMesh;
using Jobs::WorkerPool;
using MeshTestSupport::WarningCapture;
using Rendering::Mesh;
using Rendering::MeshRenderer;
using Rendering::SkinWeights;
using Renderer::Common::Vertex;

namespace
{
    constexpr float kHalfRoot = 0.70710678f;
    constexpr JointMatrix kIdentity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};

    SkinWeights Follows(const std::uint16_t first, const float weight, const std::uint16_t second = 0)
    {
        SkinWeights result;
        result.joints[0] = first;
        result.joints[1] = second;
        result.weights[0] = weight;
        result.weights[1] = 1.0f - weight;
        return result;
    }

    void ExpectAt(const Vertex &vertex, const float x, const float y, const float z)
    {
        EXPECT_NEAR(vertex.position[0], x, 1e-4f);
        EXPECT_NEAR(vertex.position[1], y, 1e-4f);
        EXPECT_NEAR(vertex.position[2], z, 1e-4f);
    }

    /// Root with the bone A, its child B one up, and beside A the object Skin with a quad: vertices 0 and 1 follow A, 2 and 3
    /// follow B. Every joint's bind matrix takes the bone's place in the root off again.
    struct Figure
    {
        std::shared_ptr<GameObject> root = GameObject::Create("Root");
        std::shared_ptr<GameObject> a = GameObject::Create("A");
        std::shared_ptr<GameObject> b = GameObject::Create("B");
        std::shared_ptr<GameObject> body = GameObject::Create("Body");
        std::shared_ptr<Mesh> mesh = Mesh::Create(Mesh::MakeQuad());
        MeshRenderer *renderer = nullptr;
        SkinnedMesh *skinned = nullptr;

        static std::shared_ptr<Skin> MakeSkin()
        {
            NodeTree tree;
            tree.nodes = {{"A", {1}}, {"B", {}}, {"Body", {}}};
            tree.roots = {0, 2};
            std::vector<Skin::Joint> joints(2);
            for (std::size_t i = 0; i < 2; ++i)
            {
                joints[i].node = i;
                for (std::size_t row = 0; row < 4; ++row)
                {
                    for (std::size_t column = 0; column < 4; ++column)
                    {
                        joints[i].inverseBindMatrix(row, column) = row == column ? 1.0f : 0.0f;
                    }
                }
            }
            joints[1].inverseBindMatrix(1, 3) = -1.0f;
            return std::make_shared<Skin>(std::move(joints), std::make_shared<const NodeTree>(std::move(tree)));
        }

        Figure()
        {
            for (const auto &object : {root, a, b, body})
            {
                object->CreatePositionable();
            }
            root->AddChild(a, false);
            a->AddChild(b, false);
            root->AddChild(body, false);
            b->GetPositionable()->SetLocalPosition({0.0f, 1.0f, 0.0f});
            mesh->SetSkinWeights({Follows(0, 1), Follows(0, 1), Follows(1, 1), Follows(1, 1)});
            renderer = body->AddComponent<MeshRenderer>();
            renderer->SetMesh(mesh);
            skinned = body->AddComponent<SkinnedMesh>();
            skinned->SetSkin(MakeSkin());
        }

        void Pose() const
        {
            IRenderable *const one[] = {renderer};
            SkinnedMesh::Pose(one);
        }
        [[nodiscard]] const Vertex &Rest(const std::size_t i) const { return mesh->GetVertices()[i]; }
        [[nodiscard]] const Vertex &Drawn(const std::size_t i) const { return renderer->GetDrawnMesh()->GetVertices()[i]; }
    };

    class SkinnedMeshTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!Animator::IsInBuild())
            {
                GTEST_SKIP() << "no animation module in this build";
            }
        }
    };
}

TEST(SkinningTest, AVertexGoesWhereItsJointsTakeItByTheirWeights)
{
    std::vector<Vertex> source(2);
    source[0].position[0] = 1.0f;
    source[0].normal[0] = 1.0f;
    source[0].tangent[1] = 1.0f;
    source[0].tangent[3] = -1.0f;
    source[0].texCoord[0] = 0.25f;
    source[1].position[2] = 3.0f;
    // The second joint: a quarter turn around z at double size, then 10 along x
    const std::array<JointMatrix, 2> joints = {kIdentity, JointMatrix{0, -2, 0, 10, 2, 0, 0, 0, 0, 0, 2, 0}};
    const std::vector<SkinWeights> weights = {Follows(1, 1), Follows(0, 0.5f, 1)};
    std::vector<Vertex> target = source;
    const BoundingBox bounds = Animation::SkinVertices(source, weights, joints, target, 0, 2);

    ExpectAt(target[0], 10.0f, 2.0f, 0.0f);
    EXPECT_NEAR(target[0].normal[1], 1.0f, 1e-6f) << "turned, and still 1 long";
    EXPECT_NEAR(target[0].tangent[0], -1.0f, 1e-6f);
    EXPECT_EQ(target[0].tangent[3], -1.0f);
    EXPECT_EQ(target[0].texCoord[0], 0.25f);
    ExpectAt(target[1], 5.0f, 0.0f, 4.5f);
    EXPECT_EQ(target[1].normal[0], 0.0f) << "no normal stays none";
    EXPECT_NEAR(bounds.min.x, 5.0f, 1e-5f);
    EXPECT_NEAR(bounds.max.x, 10.0f, 1e-5f);
    EXPECT_NEAR(bounds.max.z, 4.5f, 1e-5f);
}

TEST(SkinningTest, AMeshKnowsHowManyJointsItsWeightsName)
{
    const auto mesh = Mesh::Create(Mesh::MakeQuad());
    EXPECT_EQ(mesh->GetSkinJointCount(), 0u);
    ASSERT_TRUE(mesh->SetSkinWeights({Follows(0, 1), Follows(7, 1), Follows(1, 1), Follows(2, 1)}));
    EXPECT_EQ(mesh->GetSkinJointCount(), 8u);
    ASSERT_TRUE(mesh->SetData(Mesh::MakeQuad()));
    EXPECT_EQ(mesh->GetSkinJointCount(), 0u);
}

TEST(SkinningTest, VerticesMovedInPlaceAreANewVersionWithTheBoundsGiven)
{
    const auto mesh = Mesh::Create(Mesh::MakeQuad());
    const std::uint64_t version = mesh->GetVersion();
    ASSERT_EQ(mesh->EditVertices().size(), 4u);
    mesh->EditVertices()[0].position[0] = -9.0f;
    mesh->VerticesMoved({Math::Vector3(-9.0f, -1.0f, 0.0f), Math::Vector3(1.0f, 1.0f, 0.0f)});
    EXPECT_GT(mesh->GetVersion(), version);
    EXPECT_FLOAT_EQ(mesh->GetBounds().min.x, -9.0f);
    EXPECT_FLOAT_EQ(mesh->GetSubmeshes()[0].bounds.min.x, -9.0f);

    const auto cube = Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube);
    const std::uint64_t cubeVersion = cube->GetVersion();
    EXPECT_TRUE(cube->EditVertices().empty());
    cube->VerticesMoved({});
    EXPECT_EQ(cube->GetVersion(), cubeVersion) << "the built-in ones never change";
}

TEST_F(SkinnedMeshTest, TheMeshFollowsItsBonesAndTheFilesMeshStays)
{
    const Figure figure;
    figure.Pose();
    ASSERT_NE(figure.renderer->GetDrawnMesh(), figure.mesh) << "it draws a copy";
    for (std::size_t i = 0; i < 4; ++i)
    {
        ExpectAt(figure.Drawn(i), figure.Rest(i).position[0], figure.Rest(i).position[1], figure.Rest(i).position[2]);
    }
    figure.b->GetPositionable()->SetLocalPosition({5.0f, 1.0f, 0.0f});
    figure.Pose();
    ExpectAt(figure.Drawn(0), figure.Rest(0).position[0], figure.Rest(0).position[1], 0.0f);
    ExpectAt(figure.Drawn(2), figure.Rest(2).position[0] + 5.0f, figure.Rest(2).position[1], 0.0f);
    EXPECT_GT(figure.renderer->GetWorldBounds()->max.x, 5.0f) << "the bounds follow, so it is not culled where it draws";
    EXPECT_EQ(figure.renderer->GetMesh(), figure.mesh);
    EXPECT_LT(figure.mesh->GetBounds().max.x, 1.0f);
}

TEST_F(SkinnedMeshTest, WhereTheObjectWithTheMeshIsDoesNotMatter)
{
    const Figure figure;
    figure.root->GetPositionable()->SetPosition({100.0f, 0.0f, 0.0f});
    figure.body->GetPositionable()->SetLocalPosition({0.0f, 7.0f, 0.0f});
    figure.body->GetPositionable()->SetLocalScale({2.0f, 2.0f, 2.0f});
    figure.Pose();
    const Math::Vector3 centre = figure.renderer->GetWorldBounds()->GetCenter();
    EXPECT_NEAR(centre.x, 100.0f, 1e-3f);
    EXPECT_NEAR(centre.y, 0.0f, 1e-3f);
}

TEST_F(SkinnedMeshTest, NothingIsDoneWhileNoBoneMoves)
{
    const Figure figure;
    figure.Pose();
    const std::uint64_t version = figure.renderer->GetDrawnMesh()->GetVersion();
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh()->GetVersion(), version) << "no upload to the graphics card either";
    figure.a->GetPositionable()->SetLocalPosition({0.0f, 1.0f, 0.0f});
    figure.Pose();
    EXPECT_GT(figure.renderer->GetDrawnMesh()->GetVersion(), version);
}

TEST_F(SkinnedMeshTest, ItGoesBackToTheFilesMeshWhenItIsOffOrGone)
{
    const Figure figure;
    figure.Pose();
    figure.skinned->SetActive(false);
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), figure.mesh);
    figure.skinned->SetActive(true);
    figure.Pose();
    EXPECT_NE(figure.renderer->GetDrawnMesh(), figure.mesh);
    figure.skinned->SetSkin(nullptr);
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), figure.mesh);
    figure.skinned->SetSkin(Figure::MakeSkin());
    figure.Pose();
    EXPECT_NE(figure.renderer->GetDrawnMesh(), figure.mesh);
    figure.skinned->OnDestroy();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), figure.mesh);
}

TEST_F(SkinnedMeshTest, AnotherMeshOnTheRendererIsBentInstead)
{
    const Figure figure;
    figure.Pose();
    const auto other = Mesh::Create(Mesh::MakeCube());
    figure.renderer->SetMesh(other);
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), other) << "it has no weights";
    ASSERT_TRUE(other->SetSkinWeights(std::vector<SkinWeights>(other->GetVertices().size(), Follows(1, 1))));
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh()->GetVertices().size(), other->GetVertices().size());
    EXPECT_NE(figure.renderer->GetDrawnMesh(), other);
}

TEST_F(SkinnedMeshTest, AMeshThatIsDeformedByAnotherIsLeftAlone)
{
    const Figure figure;
    const auto softBody = Mesh::Create(Mesh::MakeQuad());
    figure.renderer->SetDeformedMesh(softBody);
    figure.Pose();
    figure.b->GetPositionable()->SetLocalPosition({5.0f, 1.0f, 0.0f});
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), softBody);
    figure.skinned->OnDestroy();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), softBody);
}

TEST_F(SkinnedMeshTest, WeightsForMoreJointsThanTheSkinHasAreWarnedAboutOnce)
{
    const Figure figure;
    figure.Pose();
    ASSERT_TRUE(figure.mesh->SetSkinWeights(std::vector<SkinWeights>(4, Follows(2, 1))));
    const WarningCapture capture;
    figure.Pose();
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), figure.mesh);
    EXPECT_EQ(capture.messages.size(), 1u);
}

TEST_F(SkinnedMeshTest, AMissingBoneLeavesItsVerticesWhereTheFileHasThem)
{
    const Figure figure;
    figure.Pose();
    figure.a->RemoveChild(figure.b);
    figure.b->SetName("Elsewhere");
    const Figure other; // the bone is not there from the start
    other.a->RemoveChild(other.b);
    const WarningCapture capture;
    other.Pose();
    EXPECT_EQ(capture.messages.size(), 1u);
    other.a->GetPositionable()->SetLocalPosition({3.0f, 0.0f, 0.0f});
    other.Pose();
    ExpectAt(other.Drawn(0), other.Rest(0).position[0] + 3.0f, other.Rest(0).position[1], 0.0f);
    ExpectAt(other.Drawn(2), other.Rest(2).position[0], other.Rest(2).position[1], 0.0f);
}

TEST_F(SkinnedMeshTest, AMeshMovedToAnotherCharacterFollowsThatOne)
{
    const Figure figure;
    const Figure wearer;
    figure.Pose();
    wearer.b->GetPositionable()->SetLocalPosition({5.0f, 1.0f, 0.0f});
    wearer.root->AddChild(figure.body, false);
    figure.Pose();
    ExpectAt(figure.Drawn(2), figure.Rest(2).position[0] + 5.0f, figure.Rest(2).position[1], 0.0f);

    // Alone it finds no bones, says so once, and finds them again under a character
    wearer.root->RemoveChild(figure.body);
    {
        const WarningCapture capture;
        figure.Pose();
        figure.Pose();
        EXPECT_EQ(capture.messages.size(), 1u);
    }
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), figure.mesh);
    figure.root->AddChild(figure.body, false);
    figure.Pose();
    ExpectAt(figure.Drawn(2), figure.Rest(2).position[0], figure.Rest(2).position[1], 0.0f);
}

TEST_F(SkinnedMeshTest, AnyNumberOfWorkersGivesTheSameMesh)
{
    const auto bent = [](const unsigned workers)
    {
        const Figure figure;
        const auto sphere = Mesh::Create(Mesh::MakeSphere(100, 100));
        std::vector<SkinWeights> weights;
        for (std::size_t i = 0; i < sphere->GetVertices().size(); ++i)
        {
            weights.push_back(Follows(0, static_cast<float>(i % 11) / 10.0f, 1));
        }
        EXPECT_TRUE(sphere->SetSkinWeights(std::move(weights)));
        figure.renderer->SetMesh(sphere);
        figure.b->GetPositionable()->SetLocalRotation(Math::Quaternion(kHalfRoot, 0.0f, kHalfRoot, 0.0f));
        WorkerPool pool(workers, std::chrono::nanoseconds(0));
        IRenderable *const one[] = {figure.renderer};
        SkinnedMesh::Pose(one, pool);
        const Mesh &drawn = *figure.renderer->GetDrawnMesh();
        const BoundingBox around = Mesh::ComputeBounds(drawn.GetVertices());
        EXPECT_FLOAT_EQ(drawn.GetBounds().min.x, around.min.x) << "the pieces' boxes add up";
        EXPECT_FLOAT_EQ(drawn.GetBounds().max.z, around.max.z);
        std::vector<float> positions;
        for (const Vertex &vertex : drawn.GetVertices())
        {
            positions.insert(positions.end(), {vertex.position[0], vertex.position[1], vertex.position[2], vertex.normal[0]});
        }
        return positions;
    };
    EXPECT_EQ(bent(0), bent(4));
}

TEST_F(SkinnedMeshTest, AModelsClipBendsItsMeshWhenTheSceneIsDrawn)
{
    const auto model = Rendering::Model::LoadFromMemory(GltfTest::SkinnedQuad().ToGlb());
    ASSERT_NE(model, nullptr);
    const auto instance = model->Instantiate();
    const auto body = instance->FindChildRecursive("Body");
    ASSERT_NE(body, nullptr);
    ASSERT_NE(body->GetComponent<SkinnedMesh>(), nullptr);
    EXPECT_EQ(body->GetComponent<SkinnedMesh>()->GetSkin(), model->GetSkins()[0]);
    const auto scene = Scene::Create("Skinned");
    scene->AddRootGameObject(instance);
    scene->ProcessAttachQueue();
    instance->GetComponent<Animator>()->Play("Bend", {.loop = false});
    instance->GetComponent<Animator>()->SetTime(1.0f);
    scene->LateUpdate();

    RenderTests::RecordingRenderer renderer;
    Camera camera;
    camera.SetPosition({0.0f, 0.0f, 5.0f});
    scene->Render(&renderer, camera);
    const auto &rest = model->GetMeshes()[0]->GetVertices();
    const auto &drawn = body->GetComponent<MeshRenderer>()->GetDrawnMesh()->GetVertices();
    ASSERT_EQ(drawn.size(), 4u);
    // The hip went up by one. The upper two vertices are half way between that and the knee's quarter turn as well.
    ExpectAt(drawn[0], rest[0].position[0], rest[0].position[1] + 1.0f, 0.0f);
    ExpectAt(drawn[2], (rest[2].position[0] - rest[2].position[1]) / 2.0f,
             (rest[2].position[1] + rest[2].position[0]) / 2.0f + 1.0f, 0.0f);
    scene->Clear();
}

TEST(SkinnedMeshModuleTest, ABuildWithoutTheModuleDrawsTheFilesMesh)
{
    if (Animator::IsInBuild())
    {
        GTEST_SKIP() << "the module is in this build";
    }
    const Figure figure;
    figure.b->GetPositionable()->SetLocalPosition({5.0f, 1.0f, 0.0f});
    figure.Pose();
    EXPECT_EQ(figure.renderer->GetDrawnMesh(), figure.mesh);
}

namespace
{
    /// Characters of 60 bones and 6,000 vertices, four bones to a vertex, and a clip that turns every bone at 30 keys a second
    struct Crowd
    {
        std::vector<std::shared_ptr<GameObject>> roots;
        std::vector<Animator *> animators;
        std::vector<IRenderable *> renderables;

        explicit Crowd(const int characters)
        {
            constexpr std::size_t kBones = 60;
            constexpr std::size_t kLimb = 12;
            NodeTree nodes;
            for (std::size_t i = 0; i < kBones; ++i)
            {
                nodes.nodes.push_back({"Bone" + std::to_string(i), {}});
                i % kLimb == 0 ? nodes.roots.push_back(i) : nodes.nodes[i - 1].children.push_back(i);
            }
            const auto tree = std::make_shared<const NodeTree>(std::move(nodes));
            std::vector<Skin::Joint> joints(kBones);
            std::vector<Animation::AnimationChannel> channels(kBones);
            for (std::size_t i = 0; i < kBones; ++i)
            {
                joints[i].node = i;
                for (std::size_t axis = 0; axis < 4; ++axis)
                {
                    joints[i].inverseBindMatrix(axis, axis) = 1.0f;
                }
                channels[i].node = i;
                channels[i].path = Animation::ChannelPath::Rotation;
                for (int key = 0; key <= 30; ++key)
                {
                    const float half = std::sin(static_cast<float>(key) * 0.2f) * 0.1f;
                    channels[i].times.push_back(static_cast<float>(key) / 30.0f);
                    channels[i].values.insert(channels[i].values.end(), {std::sin(half), 0.0f, 0.0f, std::cos(half)});
                }
            }
            const auto skin = std::make_shared<Skin>(std::move(joints), tree);
            const auto clip = std::make_shared<Animation::AnimationClip>("Wave", 1.0f, std::move(channels), tree);
            const auto mesh = Mesh::Create(Mesh::MakeSphere(59, 99));
            std::vector<SkinWeights> weights(mesh->GetVertices().size());
            for (std::size_t i = 0; i < weights.size(); ++i)
            {
                for (std::size_t influence = 0; influence < 4; ++influence)
                {
                    weights[i].joints[influence] = static_cast<std::uint16_t>((i / 100 + influence) % kBones);
                    weights[i].weights[influence] = 0.25f;
                }
            }
            mesh->SetSkinWeights(std::move(weights));
            for (int c = 0; c < characters; ++c)
            {
                const auto root = GameObject::Create("Character");
                root->CreatePositionable();
                std::shared_ptr<GameObject> parent;
                for (std::size_t i = 0; i < kBones; ++i)
                {
                    const auto bone = GameObject::Create("Bone" + std::to_string(i));
                    bone->CreatePositionable();
                    (i % kLimb == 0 ? root : parent)->AddChild(bone, false);
                    parent = bone;
                }
                const auto body = GameObject::Create("Body");
                body->CreatePositionable();
                root->AddChild(body, false);
                auto *const renderer = body->AddComponent<MeshRenderer>();
                renderer->SetMesh(mesh);
                body->AddComponent<SkinnedMesh>()->SetSkin(skin);
                renderables.push_back(renderer);
                animators.push_back(root->AddComponent<Animator>());
                animators.back()->Play(clip);
                roots.push_back(root);
            }
        }
    };

    class SkinningBenchTest : public ::testing::TestWithParam<int>
    {
    };
}

TEST_P(SkinningBenchTest, CharactersThatMove)
{
#ifndef NDEBUG
    GTEST_SKIP() << "timings are read from optimised builds only";
#endif
    if (!Animator::IsInBuild())
    {
        GTEST_SKIP() << "no animation module in this build";
    }
    const Crowd crowd(GetParam());
    const auto print = [](const char *name, const unsigned workers, std::vector<double> microseconds)
    {
        std::ranges::sort(microseconds);
        std::printf("[BENCH] kind=skinning case=%s characters=%d workers=%u median_us=%.0f worst_us=%.0f\n", name, GetParam(),
                    workers, microseconds[microseconds.size() / 2], microseconds.back());
        std::fflush(stdout);
    };
    const auto time = [](const auto &work)
    {
        const auto start = std::chrono::steady_clock::now();
        work();
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    };
    for (const unsigned workers : {0u, WorkerPool::DefaultWorkerCount()})
    {
        WorkerPool pool(workers);
        std::vector<double> animate;
        std::vector<double> skin;
        for (int frame = 0; frame < 60; ++frame)
        {
            animate.push_back(time([&]
            {
                for (Animator *const animator : crowd.animators)
                {
                    animator->Step(1.0f / 60.0f);
                }
            }));
            skin.push_back(time([&] { SkinnedMesh::Pose(crowd.renderables, pool); }));
        }
        if (workers == 0)
        {
            print("animate", workers, std::move(animate));
        }
        print("skin", workers, std::move(skin));
        EXPECT_GT(crowd.renderables.front()->AsMeshRenderer()->GetDrawnMesh()->GetVersion(), 50u) << "it was bent every frame";
        if (WorkerPool::DefaultWorkerCount() == 0)
        {
            break;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Characters, SkinningBenchTest, ::testing::Values(1, 10, 100),
                         [](const auto &info) { return std::to_string(info.param); });

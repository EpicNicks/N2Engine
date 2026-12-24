#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "engine/Camera.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/animation/SkinnedMesh.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/Model.hpp"
#include "engine/sceneManagement/Scene.hpp"

#include "../rendering/RecordingRenderer.hpp"

// A character as an artist made it (tests/assets/models/skeleton_minion.glb, by Kay Lousberg, CC0): 41 joints, nine skinned
// meshes and three clips, from the file to the vertices that are drawn. The places expected here were worked out from the file by
// a separate program, not by the engine.

using namespace N2Engine;
using Animation::Animator;
using Animation::SkinnedMesh;
using Rendering::MeshRenderer;
using Rendering::Model;

namespace
{
    std::shared_ptr<Model> LoadMinion()
    {
        const std::filesystem::path path = std::filesystem::path(N2_TEST_ASSETS_DIR) / "models" / "skeleton_minion.glb";
        std::ifstream file(path, std::ios::binary);
        EXPECT_TRUE(file.is_open()) << path.string();
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        return Model::LoadFromMemory(bytes, path.parent_path(), {}, "skeleton_minion");
    }

    void ExpectNear(const Math::Vector3 &at, const Math::Vector3 &expected, const std::string &what)
    {
        EXPECT_NEAR(at.x, expected.x, 1e-3f) << what;
        EXPECT_NEAR(at.y, expected.y, 1e-3f) << what;
        EXPECT_NEAR(at.z, expected.z, 1e-3f) << what;
    }

    Math::Vector3 PlaceOf(const GameObject &character, const std::string &bone)
    {
        const auto object = character.FindChildRecursive(bone);
        EXPECT_NE(object, nullptr) << bone;
        return object ? object->GetPositionable()->GetPosition() : Math::Vector3(0.0f, 0.0f, 0.0f);
    }

    /// The meshes under `object`, as they are drawn
    void AddBounds(const GameObject &object, Math::Vector3 &low, Math::Vector3 &high, int &skinned)
    {
        if (const auto *const renderer = object.GetComponent<MeshRenderer>())
        {
            skinned += object.GetComponent<SkinnedMesh>() != nullptr ? 1 : 0;
            for (const auto &vertex : renderer->GetDrawnMesh()->GetVertices())
            {
                const Math::Vector3 at = object.GetPositionable()->TransformPoint(
                    Math::Vector3(vertex.position[0], vertex.position[1], vertex.position[2]));
                low = Math::Vector3(std::min(low.x, at.x), std::min(low.y, at.y), std::min(low.z, at.z));
                high = Math::Vector3(std::max(high.x, at.x), std::max(high.y, at.y), std::max(high.z, at.z));
            }
        }
        for (const auto &child : object.GetChildren())
        {
            AddBounds(*child, low, high, skinned);
        }
    }

    class RiggedModelTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!Animator::IsInBuild())
            {
                GTEST_SKIP() << "no animation module in this build";
            }
            model = LoadMinion();
            ASSERT_NE(model, nullptr);
            character = model->Instantiate();
            ASSERT_NE(character, nullptr);
            animator = character->GetComponent<Animator>();
            ASSERT_NE(animator, nullptr);
        }

        std::shared_ptr<Model> model;
        std::shared_ptr<GameObject> character;
        Animator *animator = nullptr;
    };
}

TEST(RiggedModelImportTest, TheCharacterComesWithItsSkinAndItsClips)
{
    const auto model = LoadMinion();
    ASSERT_NE(model, nullptr);
    EXPECT_TRUE(model->GetImportWarnings().empty());
    EXPECT_EQ(model->GetMeshes().size(), 9u);
    ASSERT_EQ(model->GetSkins().size(), 1u);
    EXPECT_EQ(model->GetSkins()[0]->GetJoints().size(), 41u);
}

TEST_F(RiggedModelTest, EveryClipPutsTheMeshesWhereTheFileSays)
{
    struct Expected
    {
        const char *clip;
        float time;
        Math::Vector3 low, high, hand, foot;
    };
    const Expected all[] = {
        {"Idle", 0.5f, {-0.6456f, -0.0001f, -0.4583f}, {0.6620f, 2.1287f, 0.4577f}, {-0.4903f, 0.6262f, 0.1077f}, {0.2349f, 0.1452f, -0.0648f}},
        {"Walking_A", 0.25f, {-0.6547f, -0.0056f, -0.4584f}, {0.6581f, 2.1361f, 0.4538f}, {-0.5017f, 0.8219f, 0.1663f}, {0.1709f, 0.1398f, -0.1188f}},
        {"Walking_A", 0.5f, {-0.6679f, -0.0524f, -0.4584f}, {0.6435f, 2.1258f, 0.4625f}, {-0.5150f, 0.7304f, -0.1340f}, {0.1709f, 0.1922f, -0.2210f}},
        {"1H_Melee_Attack_Chop", 0.5f, {-0.6500f, -0.0013f, -0.7490f}, {0.6742f, 2.1429f, 0.3869f}, {-0.4947f, 1.0932f, 0.2974f}, {0.2035f, 0.1669f, -0.0916f}},
    };
    ASSERT_EQ(animator->GetClips().size(), 3u);
    const auto scene = Scene::Create("Rigged");
    scene->AddRootGameObject(character);
    scene->ProcessAttachQueue();
    RenderTests::RecordingRenderer renderer;
    Camera camera;
    camera.SetPosition({0.0f, 1.0f, 5.0f});
    for (const Expected &expected : all)
    {
        const std::string what = std::string(expected.clip) + " at " + std::to_string(expected.time);
        ASSERT_TRUE(animator->Play(expected.clip)) << what;
        animator->SetTime(expected.time);
        animator->Step(0.0f);
        scene->Render(&renderer, camera);
        ExpectNear(PlaceOf(*character, "handslot.r"), expected.hand, what + ", hand");
        ExpectNear(PlaceOf(*character, "foot.l"), expected.foot, what + ", foot");
        Math::Vector3 low(9.0f, 9.0f, 9.0f);
        Math::Vector3 high(-9.0f, -9.0f, -9.0f);
        int skinned = 0;
        AddBounds(*character, low, high, skinned);
        EXPECT_EQ(skinned, 9) << what;
        ExpectNear(low, expected.low, what + ", lowest corner");
        ExpectNear(high, expected.high, what + ", highest corner");
    }
    scene->Clear();
}

TEST_F(RiggedModelTest, AnAttackOfTheUpperBodyLeavesTheLegsWalking)
{
    const auto arm = character->FindChildRecursive("lowerarm.r");
    ASSERT_NE(arm, nullptr);
    ASSERT_TRUE(animator->Play("1H_Melee_Attack_Chop"));
    animator->SetTime(0.5f);
    animator->Step(0.0f);
    const Math::Quaternion attacking = arm->GetPositionable()->GetLocalRotation();

    animator->SetLayerMask(1, {"chest"});
    ASSERT_TRUE(animator->Play("Walking_A"));
    ASSERT_TRUE(animator->Play("1H_Melee_Attack_Chop", {.layer = 1}));
    animator->SetTime(0.25f);
    animator->SetTime(0.5f, 1);
    animator->Step(0.0f);
    ExpectNear(PlaceOf(*character, "foot.l"), {0.1709f, 0.1398f, -0.1188f}, "the walk's foot");
    const Math::Quaternion both = arm->GetPositionable()->GetLocalRotation();
    EXPECT_NEAR(both.GetX(), attacking.GetX(), 1e-5f);
    EXPECT_NEAR(both.GetY(), attacking.GetY(), 1e-5f);
    EXPECT_NEAR(both.GetZ(), attacking.GetZ(), 1e-5f);
    EXPECT_NEAR(both.GetW(), attacking.GetW(), 1e-5f);
}

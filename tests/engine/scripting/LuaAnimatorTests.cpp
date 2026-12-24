// The Animator from Lua (docs/animation.html#lua)

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/AnimationClip.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/scripting/LuaHandles.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;

namespace
{
    std::string ErrorOf(const std::string &code)
    {
        const sol::protected_function_result result =
            LuaRuntime::Instance().GetState().safe_script(code, sol::script_pass_on_error);
        if (result.valid())
        {
            return {};
        }
        const sol::error error = result;
        return error.what();
    }

    class LuaAnimatorTest : public ::testing::Test
    {
    protected:
        std::shared_ptr<GameObject> root = GameObject::Create("Root");
        std::shared_ptr<GameObject> hand = GameObject::Create("Hand");
        Animation::Animator *animator = nullptr;

        void SetUp() override
        {
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
            root->CreatePositionable();
            hand->CreatePositionable();
            root->AddChild(hand, false);
            Animation::NodeTree nodes;
            nodes.nodes = {{"Hand", {}}};
            nodes.roots = {0};
            const auto shared = std::make_shared<const Animation::NodeTree>(nodes);
            const auto clip = [&](const std::string &name, const float to)
            {
                Animation::AnimationChannel channel;
                channel.times = {0.0f, 2.0f};
                channel.values = {0.0f, 0.0f, 0.0f, to, 0.0f, 0.0f};
                return std::make_shared<Animation::AnimationClip>(name, 2.0f, std::vector{channel}, shared);
            };
            animator = root->AddComponent<Animation::Animator>();
            animator->SetClips({clip("Walk", 4.0f), nullptr, clip("Run", 8.0f)});
            LuaRuntime::Instance().GetState()["root"] = GameObjectRef(root);
        }

        void TearDown() override { LuaRuntime::Instance().GetState()["root"] = sol::lua_nil; }
    };
}

TEST_F(LuaAnimatorTest, AScriptReadsAndSetsIt)
{
    EXPECT_EQ(ErrorOf(R"(
        local animator = root:GetComponent('Animator')
        local names = animator:GetClipNames()
        assert(#names == 2 and names[1] == 'Walk' and names[2] == 'Run')
        assert(animator:GetClip() == nil and animator:GetDuration() == 0 and not animator:IsPlaying())
        assert(animator:GetSpeed() == 1 and animator:GetLoop() and not animator:GetPlayOnStart())
        animator:SetSpeed(2)
        animator:SetLoop(false)
        animator:SetPlayOnStart(true)
        assert(animator:GetSpeed() == 2 and not animator:GetLoop() and animator:GetPlayOnStart())
        assert(animator:Play('Jump') == false)
    )"), "");
}

TEST_F(LuaAnimatorTest, AScriptPlaysAndFades)
{
    if (!Animation::Animator::IsInBuild())
    {
        GTEST_SKIP() << "no animation module in this build";
    }
    ASSERT_EQ(ErrorOf(R"(
        local animator = root:GetComponent('Animator')
        assert(animator:Play('Walk'))
        assert(animator:GetClip() == 'Walk' and animator:GetDuration() == 2 and animator:IsPlaying())
        animator:SetTime(1)
        assert(animator:GetTime() == 1)
    )"), "");
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(hand->GetPositionable()->GetLocalPosition().x, 2.0f);
    ASSERT_EQ(ErrorOf("assert(root:GetComponent('Animator'):Play('Run', { fade = 0.5, loop = false }))"), "");
    animator->Step(0.0f);
    animator->Step(5.0f);
    EXPECT_FLOAT_EQ(hand->GetPositionable()->GetLocalPosition().x, 8.0f);
    EXPECT_EQ(ErrorOf(R"(
        local animator = root:GetComponent('Animator')
        assert(not animator:IsPlaying() and animator:GetClip() == 'Run')
        animator:Stop()
        assert(animator:GetClip() == nil)
    )"), "");
    EXPECT_FLOAT_EQ(hand->GetPositionable()->GetLocalPosition().x, 0.0f);
}

TEST_F(LuaAnimatorTest, AScriptBlendsAndUsesLayers)
{
    if (!Animation::Animator::IsInBuild())
    {
        GTEST_SKIP() << "no animation module in this build";
    }
    ASSERT_EQ(ErrorOf(R"(
        local animator = root:GetComponent('Animator')
        assert(animator:PlayBlend({ { 'Walk', 1 }, { 'Run', 3 } }))
        animator:SetBlend(2)
        assert(animator:GetBlend() == 2 and animator:GetDuration() == 2)
        animator:SetTime(1)
        assert(animator:Play('Walk', { layer = 1, loop = false, fadeOut = 0.5 }))
        assert(animator:GetClip(1) == 'Walk' and animator:IsPlaying(1) and animator:GetTime(1) == 0)
        animator:SetLayerMask(1, { 'Hand' })
        animator:SetLayerWeight(1, 0)
        assert(animator:GetLayerWeight(1) == 0)
        animator:AddEvent('Walk', 0.25, 'step')
    )"), "");
    ASSERT_EQ(animator->GetEvents().size(), 1u);
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(hand->GetPositionable()->GetLocalPosition().x, 3.0f) << "half way to between 4 and 8";
    EXPECT_EQ(ErrorOf(R"(
        local animator = root:GetComponent('Animator')
        animator:StopLayer(1, 0.1)
        assert(not animator:IsPlaying(1) and animator:IsPlaying())
        animator:SetLayerMask(1)
        animator:ClearEvents()
    )"), "");
    EXPECT_TRUE(animator->GetEvents().empty());
}

TEST_F(LuaAnimatorTest, WrongArgumentsAreErrors)
{
    const auto fails = [](const std::string &call, const std::string &says)
    {
        const std::string error = ErrorOf("root:GetComponent('Animator'):" + call);
        EXPECT_NE(error.find(says), std::string::npos) << call << ": " << error;
    };
    fails("Play('Walk', { fade = -1 })", "'fade' must be");
    fails("Play('Walk', { fade = 'slow' })", "'fade' must be");
    fails("Play('Walk', { fade = 0/0 })", "'fade' must be");
    fails("Play('Walk', { loop = 1 })", "'loop' must be");
    fails("SetTime(1/0)", "finite");
    fails("Play('Walk', { layer = 8 })", "whole number from 0 to 7");
    fails("Play('Walk', { layer = 'top' })", "whole number from 0 to 7");
    fails("GetClip(0.5)", "whole number from 0 to 7");
    fails("PlayBlend({ 'Walk', 'Run' })", "its name and a number");
    fails("SetLayerMask(1, { 3 })", "list of strings");
    fails("SetLayerWeight(1, 2)", "between 0 and 1");
    fails("AddEvent('Walk', -1, 'x')", "0 or more");
    fails("SetSpeed(-1)", "between 0 and 100");
}

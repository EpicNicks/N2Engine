#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>
#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/AnimationClip.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/animation/Sampling.hpp"
#include "engine/rendering/Model.hpp"
#include "engine/sceneManagement/Scene.hpp"

#include "../rendering/MeshTestSupport.hpp"
#include "GltfTestBuilder.hpp"

// The Animator (docs/animation.html): how a channel is sampled, which objects a clip moves, time, looping, speed, fades and what
// Stop puts back, on clips made here and on a skinned model built in the test. A build without the module (N2ENGINE_USE_ANIMATION)
// skips AnimatorTest.

using namespace N2Engine;
using Animation::AnimationChannel;
using Animation::AnimationClip;
using Animation::Animator;
using Animation::ChannelPath;
using Animation::NodeTree;
using Animation::Interpolation;
using MeshTestSupport::WarningCapture;

namespace
{
    constexpr float kHalfRoot = 0.70710678f;

    /// Root's child "Arm" and Arm's child "Hand"
    std::shared_ptr<const NodeTree> ArmNodes()
    {
        NodeTree nodes;
        nodes.nodes = {{"Arm", {1}}, {"Hand", {}}};
        nodes.roots = {0};
        return std::make_shared<const NodeTree>(std::move(nodes));
    }

    AnimationChannel MoveX(const std::size_t node, std::vector<float> times, const std::vector<float> &x)
    {
        AnimationChannel channel;
        channel.node = node;
        channel.times = std::move(times);
        for (const float value : x)
        {
            channel.values.insert(channel.values.end(), {value, 0.0f, 0.0f});
        }
        return channel;
    }

    /// `node` goes from x = `from` to `to` in `duration` seconds
    std::shared_ptr<AnimationClip> Slide(const std::string &name, const std::size_t node, const float from, const float to,
                                         const float duration = 1.0f)
    {
        return std::make_shared<AnimationClip>(name, duration, std::vector{MoveX(node, {0.0f, duration}, {from, to})}, ArmNodes());
    }

    class AnimatorTest : public ::testing::Test
    {
    protected:
        std::shared_ptr<GameObject> root = GameObject::Create("Root");
        std::shared_ptr<GameObject> arm = GameObject::Create("Arm");
        std::shared_ptr<GameObject> hand = GameObject::Create("Hand");
        Animator *animator = nullptr;

        void SetUp() override
        {
            if (!Animator::IsInBuild())
            {
                GTEST_SKIP() << "no animation module in this build";
            }
            for (const auto &object : {root, arm, hand})
            {
                object->CreatePositionable();
            }
            root->AddChild(arm, false);
            arm->AddChild(hand, false);
            arm->GetPositionable()->SetLocalPosition({100.0f, 5.0f, 0.0f});
            hand->GetPositionable()->SetLocalPosition({7.0f, 0.0f, 0.0f});
            animator = root->AddComponent<Animator>();
        }

        [[nodiscard]] float ArmX() const { return arm->GetPositionable()->GetLocalPosition().x; }
        [[nodiscard]] float HandX() const { return hand->GetPositionable()->GetLocalPosition().x; }
    };

    std::array<float, 4> Sample(const AnimationChannel &channel, const float time)
    {
        std::size_t key = 0;
        return Animation::SampleChannel(channel, time, key);
    }
}

TEST(AnimationSamplingTest, ALinearChannelGoesFromKeyToKeyAndHoldsItsEnds)
{
    const AnimationChannel channel = MoveX(0, {1.0f, 2.0f, 4.0f}, {10.0f, 20.0f, 0.0f});
    EXPECT_FLOAT_EQ(Sample(channel, -1.0f)[0], 10.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 1.0f)[0], 10.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 1.5f)[0], 15.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 2.0f)[0], 20.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 3.0f)[0], 10.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 9.0f)[0], 0.0f);
    EXPECT_FLOAT_EQ(Sample(channel, std::numeric_limits<float>::quiet_NaN())[0], 10.0f);
}

TEST(AnimationSamplingTest, WhereTheSearchBeginsNeverChangesTheResult)
{
    std::vector<float> times;
    std::vector<float> x;
    for (int i = 0; i < 20; ++i)
    {
        times.push_back(static_cast<float>(i));
        x.push_back(static_cast<float>(i * i));
    }
    const AnimationChannel channel = MoveX(0, times, x);
    for (std::size_t start = 0; start < 25; ++start)
    {
        for (const float time : {0.0f, 0.5f, 7.0f, 7.25f, 18.9f, 19.0f, 30.0f})
        {
            std::size_t key = start;
            EXPECT_EQ(Animation::SampleChannel(channel, time, key)[0], Sample(channel, time)[0]) << start << " at " << time;
            EXPECT_LT(key, times.size());
        }
    }
}

TEST(AnimationSamplingTest, StepHoldsAKeyUntilTheNext)
{
    AnimationChannel channel = MoveX(0, {0.0f, 1.0f}, {1.0f, 2.0f});
    channel.interpolation = Interpolation::Step;
    EXPECT_FLOAT_EQ(Sample(channel, 0.99f)[0], 1.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 1.0f)[0], 2.0f);
}

TEST(AnimationSamplingTest, ACubicSplineFollowsItsTangents)
{
    AnimationChannel channel;
    channel.interpolation = Interpolation::CubicSpline;
    channel.times = {0.0f, 2.0f};
    // In, value, out for each key: from 0 to 1, leaving at 1 a second and arriving at rest
    channel.values = {9, 9, 9, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 9, 9, 9};
    EXPECT_FLOAT_EQ(Sample(channel, 0.0f)[0], 0.0f);
    EXPECT_FLOAT_EQ(Sample(channel, 1.0f)[0], 0.75f) << "half way 0.5, and 2 s * 0.125 of the tangent";
    EXPECT_FLOAT_EQ(Sample(channel, 2.0f)[0], 1.0f);
}

TEST(AnimationSamplingTest, ARotationTurnsTheShorterWayAndStaysAUnitQuaternion)
{
    AnimationChannel channel;
    channel.path = ChannelPath::Rotation;
    channel.times = {0.0f, 1.0f};
    // The second key is a quarter turn around z, written with the other sign
    channel.values = {0, 0, 0, 1, 0, 0, -kHalfRoot, -kHalfRoot};
    const std::array<float, 4> half = Sample(channel, 0.5f);
    EXPECT_NEAR(std::abs(half[2]), std::sin(3.14159265f / 8.0f), 1e-5f);
    EXPECT_NEAR(std::abs(half[3]), std::cos(3.14159265f / 8.0f), 1e-5f);

    channel.interpolation = Interpolation::CubicSpline;
    channel.values = {0, 0, 0, 0, 0, 0, 0, 1, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, kHalfRoot, kHalfRoot, 0, 0, 0, 0};
    const std::array<float, 4> curved = Sample(channel, 0.3f);
    EXPECT_NEAR(curved[0] * curved[0] + curved[1] * curved[1] + curved[2] * curved[2] + curved[3] * curved[3], 1.0f, 1e-5f);
}

TEST_F(AnimatorTest, AClipMovesTheObjectsWithItsNodesNamesFromItsBeginning)
{
    ASSERT_TRUE(animator->Play(Slide("Reach", 1, 0.0f, 10.0f)));
    EXPECT_FLOAT_EQ(HandX(), 7.0f) << "nothing moves before the next step";
    animator->Step(0.25f);
    EXPECT_FLOAT_EQ(HandX(), 0.0f) << "the first step shows the beginning";
    animator->Step(0.25f);
    EXPECT_FLOAT_EQ(HandX(), 2.5f);
    EXPECT_FLOAT_EQ(animator->GetTime(), 0.25f);
    EXPECT_FLOAT_EQ(ArmX(), 100.0f) << "the clip does not move it";
    EXPECT_FLOAT_EQ(hand->GetPositionable()->GetPosition().x, 102.5f) << "it moves under its parent";
}

TEST_F(AnimatorTest, ALoopGoesRoundAndAnotherStandsAtItsEnd)
{
    const auto clip = Slide("Reach", 1, 0.0f, 10.0f);
    animator->Play(clip);
    animator->Step(0.0f);
    animator->Step(1.25f);
    EXPECT_NEAR(HandX(), 2.5f, 1e-4f);
    EXPECT_TRUE(animator->IsPlaying());

    animator->Stop();
    animator->Play(clip, {.loop = false});
    animator->Step(0.0f);
    animator->Step(1.25f);
    EXPECT_FLOAT_EQ(HandX(), 10.0f);
    EXPECT_FALSE(animator->IsPlaying());
    EXPECT_EQ(animator->GetClip(), clip) << "it is still the last one";
    // Played again after its end, it begins again
    animator->Play(clip, {.loop = false});
    animator->Step(0.5f);
    EXPECT_FLOAT_EQ(HandX(), 0.0f);
}

TEST_F(AnimatorTest, PlayingTheSameClipEveryFrameLetsItPlayOn)
{
    animator->SetClips({Slide("Reach", 1, 0.0f, 10.0f)});
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(animator->Play("Reach"));
        animator->Step(0.1f);
    }
    EXPECT_NEAR(HandX(), 4.0f, 1e-4f);
}

TEST_F(AnimatorTest, SpeedIsTheClipsTimeAndZeroHoldsIt)
{
    animator->Play(Slide("Reach", 1, 0.0f, 10.0f));
    animator->Step(0.0f);
    animator->SetSpeed(2.0f);
    animator->Step(0.25f);
    EXPECT_FLOAT_EQ(HandX(), 5.0f);
    animator->SetSpeed(0.0f);
    animator->Step(5.0f);
    EXPECT_FLOAT_EQ(HandX(), 5.0f);
    animator->SetSpeed(std::numeric_limits<float>::infinity());
    EXPECT_FLOAT_EQ(animator->GetSpeed(), 1.0f);
    animator->Step(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(HandX(), 5.0f);
}

TEST_F(AnimatorTest, SetTimeShowsThatMoment)
{
    animator->Play(Slide("Reach", 1, 0.0f, 10.0f));
    animator->SetTime(0.75f);
    animator->Step(0.1f);
    EXPECT_FLOAT_EQ(HandX(), 7.5f);
    animator->SetTime(-0.25f);
    EXPECT_FLOAT_EQ(animator->GetTime(), 0.75f) << "a loop goes round";
}

TEST_F(AnimatorTest, AFadeGoesFromOneClipToTheOther)
{
    animator->Play(Slide("Low", 1, 0.0f, 0.0f));
    animator->Step(0.0f);
    animator->Play(Slide("High", 1, 8.0f, 8.0f), {.fade = 0.4f});
    animator->Step(0.1f);
    EXPECT_FLOAT_EQ(HandX(), 0.0f) << "a fade begins where the old clip is";
    animator->Step(0.1f);
    EXPECT_NEAR(HandX(), 2.0f, 1e-4f);
    animator->Step(0.2f);
    EXPECT_NEAR(HandX(), 6.0f, 1e-4f);
    animator->Step(0.2f);
    EXPECT_FLOAT_EQ(HandX(), 8.0f);
}

TEST_F(AnimatorTest, SettingTheTimeEveryFrameDoesNotHoldUpAFade)
{
    animator->Play(Slide("A", 1, 0.0f, 0.0f));
    animator->Step(0.0f);
    animator->Play(Slide("B", 1, 0.0f, 10.0f), {.fade = 0.5f});
    for (int i = 0; i < 8; ++i)
    {
        animator->SetTime(0.5f);
        animator->Step(0.1f);
    }
    EXPECT_FLOAT_EQ(HandX(), 5.0f);
}

TEST_F(AnimatorTest, AFadeThatIsInterruptedDoesNotJump)
{
    animator->Play(Slide("A", 1, 0.0f, 0.0f));
    animator->Step(0.0f);
    animator->Play(Slide("B", 1, 8.0f, 8.0f), {.fade = 1.0f});
    animator->Step(0.0f);
    animator->Step(0.5f);
    const float before = HandX();
    animator->Play(Slide("C", 1, -8.0f, -8.0f), {.fade = 1.0f});
    animator->Step(0.0f);
    EXPECT_NEAR(HandX(), before, 1e-4f);
    animator->Step(1.0f);
    EXPECT_FLOAT_EQ(HandX(), -8.0f);
}

TEST_F(AnimatorTest, ManyFadesAtOnceStayWithinTheirLimit)
{
    for (int i = 0; i < 50; ++i)
    {
        animator->Play(Slide("Clip", 1, static_cast<float>(i), static_cast<float>(i)), {.fade = 10.0f});
        animator->Step(0.01f);
        ASSERT_TRUE(std::isfinite(HandX()));
    }
    animator->Step(10.0f);
    EXPECT_FLOAT_EQ(HandX(), 49.0f);
}

TEST_F(AnimatorTest, AHigherLayerCoversOnlyWhatItMovesAndGivesItBack)
{
    animator->Play(Slide("Walk", 0, 1.0f, 1.0f));
    animator->Play(Slide("Wave", 1, 3.0f, 3.0f), {.fade = 0.4f, .layer = 1});
    animator->Step(0.1f);
    EXPECT_FLOAT_EQ(ArmX(), 1.0f);
    EXPECT_FLOAT_EQ(HandX(), 7.0f) << "a layer fades in over the one below, here the hand's own place";
    animator->Step(0.1f);
    EXPECT_NEAR(HandX(), 6.0f, 1e-4f);
    animator->Step(0.3f);
    EXPECT_FLOAT_EQ(HandX(), 3.0f);
    EXPECT_TRUE(animator->IsPlaying(1));
    animator->StopLayer(1, 0.4f);
    EXPECT_FALSE(animator->IsPlaying(1));
    EXPECT_EQ(animator->GetClip(1), nullptr);
    animator->Step(0.1f);
    animator->Step(0.2f);
    EXPECT_NEAR(HandX(), 5.0f, 1e-4f);
    animator->Step(0.2f);
    EXPECT_FLOAT_EQ(HandX(), 7.0f);
    EXPECT_TRUE(animator->IsPlaying()) << "the layer below plays on";
    animator->StopLayer(0);
    EXPECT_FLOAT_EQ(ArmX(), 100.0f) << "the last layer puts everything back";
}

TEST_F(AnimatorTest, ALayersMaskAndWeightSayWhatItCovers)
{
    const auto both = [](const char *const name, const float x)
    {
        return std::make_shared<AnimationClip>(name, 1.0f, std::vector{MoveX(0, {0.0f}, {x}), MoveX(1, {0.0f}, {x})}, ArmNodes());
    };
    animator->Play(both("Base", 1.0f));
    animator->Play(both("Top", 3.0f), {.layer = 2});
    animator->SetLayerMask(2, {"Hand"});
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(ArmX(), 1.0f);
    EXPECT_FLOAT_EQ(HandX(), 3.0f);
    animator->SetLayerMask(2, {"Arm"});
    animator->SetLayerWeight(2, 0.5f);
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(ArmX(), 2.0f);
    EXPECT_FLOAT_EQ(HandX(), 2.0f) << "what is under a name counts too";
    animator->SetLayerMask(2, {"Tail"});
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(HandX(), 1.0f);
    animator->SetLayerMask(2, {});
    animator->SetLayerWeight(2, 7.0f);
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(ArmX(), 3.0f);
    // A layer that doesn't exist
    animator->SetLayerMask(99, {"Hand"});
    animator->SetLayerWeight(-1, 0.0f);
    animator->StopLayer(8);
    EXPECT_FALSE(animator->Play(both("Top", 3.0f), {.layer = 8}));
    EXPECT_FALSE(animator->IsPlaying(-1));
}

TEST_F(AnimatorTest, AClipWithAFadeOutLeavesItsLayerAtItsEnd)
{
    animator->Play(Slide("Walk", 1, 1.0f, 1.0f));
    animator->Play(Slide("Hit", 1, 5.0f, 5.0f), {.loop = false, .layer = 1, .fadeOut = 0.2f});
    animator->Step(0.0f);
    animator->Step(0.7f);
    EXPECT_FLOAT_EQ(HandX(), 5.0f);
    EXPECT_TRUE(animator->IsPlaying(1));
    animator->Step(0.1f); // at 0.8 of 1
    animator->Step(0.0f);
    animator->Step(0.1f);
    EXPECT_NEAR(HandX(), 3.0f, 1e-3f);
    EXPECT_FALSE(animator->IsPlaying(1));
    animator->Step(0.11f);
    EXPECT_FLOAT_EQ(HandX(), 1.0f);
}

TEST_F(AnimatorTest, ABlendMixesTheTwoClipsAroundItsNumberInStep)
{
    animator->SetClips({Slide("Idle", 1, 0.0f, 0.0f, 1.0f), Slide("Walk", 1, 0.0f, 10.0f, 2.0f), Slide("Run", 1, 0.0f, 40.0f, 1.0f)});
    ASSERT_TRUE(animator->PlayBlend({"Idle", "Walk", "Run"}, {0.0f, 2.0f, 6.0f}));
    animator->SetBlend(2.0f);
    animator->Step(0.0f);
    animator->Step(1.0f);
    EXPECT_FLOAT_EQ(HandX(), 5.0f) << "Walk alone, half way";
    EXPECT_FLOAT_EQ(animator->GetDuration(), 2.0f);
    animator->SetBlend(4.0f); // half Walk, half Run
    EXPECT_FLOAT_EQ(animator->GetDuration(), 1.5f);
    EXPECT_FLOAT_EQ(animator->GetTime(), 0.75f) << "still half way through";
    animator->Step(0.0f);
    EXPECT_NEAR(HandX(), 12.5f, 1e-3f);
    animator->SetBlend(100.0f);
    EXPECT_EQ(animator->GetClip()->GetName(), "Run");
    animator->Step(0.0f);
    EXPECT_NEAR(HandX(), 20.0f, 1e-3f);
    ASSERT_TRUE(animator->PlayBlend({"Idle", "Walk", "Run"}, {0.0f, 2.0f, 6.0f}));
    EXPECT_FLOAT_EQ(animator->GetBlend(), 100.0f) << "the same blend plays on";

    const WarningCapture capture;
    EXPECT_FALSE(animator->PlayBlend({"Idle", "Walk"}, {2.0f, 2.0f}));
    EXPECT_FALSE(animator->PlayBlend({"Idle", "Walk"}, {0.0f}));
    EXPECT_FALSE(animator->PlayBlend({}, {}));
    EXPECT_FALSE(animator->PlayBlend({"Idle", "Fly"}, {0.0f, 1.0f}));
    EXPECT_FALSE(animator->PlayBlend({"Idle"}, {std::numeric_limits<float>::quiet_NaN()}));
    EXPECT_EQ(capture.messages.size(), 5u);
}

TEST_F(AnimatorTest, EventsComeOnceEachTimeTheirMomentIsPassed)
{
    using Names = std::vector<std::string>;
    animator->SetClips({Slide("Walk", 1, 0.0f, 1.0f), Slide("Run", 1, 0.0f, 1.0f)});
    ASSERT_TRUE(animator->AddEvent("Walk", 0.6f, "right"));
    ASSERT_TRUE(animator->AddEvent("Walk", 0.0f, "begin"));
    ASSERT_TRUE(animator->AddEvent("Walk", 0.1f, "left"));
    ASSERT_TRUE(animator->AddEvent("Walk", 5.0f, "never"));
    ASSERT_TRUE(animator->AddEvent("Run", 0.1f, "run"));
    animator->Play("Walk");
    EXPECT_EQ(animator->Step(0.3f), Names{"begin"}) << "the first step is the beginning";
    EXPECT_EQ(animator->Step(0.5f), Names{"left"});
    EXPECT_EQ(animator->Step(0.0f), Names{});
    EXPECT_EQ(animator->Step(0.75f), (Names{"right", "begin", "left"})) << "in the order they are passed, over the loop's end";
    EXPECT_EQ(animator->Step(30.0f).size(), 3u) << "once in a step, however long";
    animator->SetTime(0.5f);
    EXPECT_EQ(animator->Step(0.3f), Names{}) << "a jump passes nothing";
    EXPECT_EQ(animator->Step(0.2f), Names{"right"});
    // While it fades out, a clip is silent
    animator->Play("Run", {.fade = 10.0f});
    animator->Step(0.0f);
    EXPECT_EQ(animator->Step(0.9f), Names{"run"});

    animator->Stop();
    animator->Play("Walk", {.loop = false});
    animator->Step(0.0f);
    EXPECT_EQ(animator->Step(9.0f), (Names{"left", "right"}));
    EXPECT_EQ(animator->Step(9.0f), Names{}) << "it stands at its end";
    EXPECT_FALSE(animator->AddEvent("Walk", -1.0f, "x"));
    EXPECT_FALSE(animator->AddEvent("Walk", std::numeric_limits<float>::infinity(), "x"));
}

TEST_F(AnimatorTest, EventsAreSavedAndWrongOnesInAFileAreLeftOut)
{
    EXPECT_FALSE(animator->Serialize().contains("_events")) << "a file without events doesn't mention them";
    animator->AddEvent("Walk", 0.5f, "step");
    nlohmann::json saved = animator->Serialize();
    saved["_events"].push_back({{"clip", "Walk"}, {"time", -1.0f}, {"name", "early"}});
    saved["_events"].push_back({{"clip", 3}, {"time", 1.0f}, {"name", "wrong"}});
    saved["_events"].push_back("nonsense");
    const auto other = GameObject::Create("Other");
    auto *const loaded = other->AddComponent<Animator>();
    loaded->Deserialize(saved, nullptr);
    ASSERT_EQ(loaded->GetEvents().size(), 1u);
    EXPECT_EQ(loaded->GetEvents()[0].name, "step");
    EXPECT_FLOAT_EQ(loaded->GetEvents()[0].time, 0.5f);
}

TEST_F(AnimatorTest, AnEventReachesTheObjectsComponentsWhichMayDestroyIt)
{
    class Listener final : public SerializableComponent
    {
    public:
        explicit Listener(GameObject &gameObject) : SerializableComponent(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "Listener"; }
        void OnAnimationEvent(const std::string &event) override
        {
            heard.push_back(event);
            if (event == "end")
            {
                GetGameObject().Destroy();
            }
        }
        std::vector<std::string> heard;
    };
    const auto scene = Scene::Create("Events");
    auto *const listener = root->AddComponent<Listener>();
    scene->AddRootGameObject(root);
    scene->ProcessAttachQueue();
    animator->SetClips({Slide("Walk", 1, 0.0f, 1.0f)});
    animator->AddEvent("Walk", 0.0f, "begin");
    animator->AddEvent("Walk", 0.0f, "end");
    animator->Play("Walk");
    Animator::UpdateAll(*scene, 0.1f);
    EXPECT_EQ(listener->heard, (std::vector<std::string>{"begin", "end"}));
    scene->Clear();
}

TEST_F(AnimatorTest, ASimulatedOneStepsInTheFixedStepAndPlaysOnlyItsOwnClips)
{
    const auto scene = Scene::Create("Simulated");
    animator->SetSimulated(true);
    animator->SetClips({Slide("Walk", 1, 0.0f, 10.0f)});
    scene->AddRootGameObject(root);
    scene->ProcessAttachQueue();
    animator->Play("Walk");
    Animator::UpdateAll(*scene, 0.1f, true);
    Animator::UpdateAll(*scene, 0.5f);
    EXPECT_FLOAT_EQ(HandX(), 0.0f) << "the frame's step is not for it";
    Animator::UpdateAll(*scene, 0.5f, true);
    EXPECT_FLOAT_EQ(HandX(), 5.0f);
    {
        const WarningCapture capture;
        EXPECT_FALSE(animator->Play(Slide("Foreign", 1, 1.0f, 1.0f)));
        EXPECT_EQ(capture.messages.size(), 1u);
    }

    std::vector<std::byte> state;
    animator->SaveSimulationState(state);
    // Every cut of it, and a clip that isn't there, is refused and changes nothing
    for (std::size_t size = 0; size < state.size(); ++size)
    {
        EXPECT_FALSE(animator->LoadSimulationState(std::span(state).first(size)).has_value()) << size;
    }
    EXPECT_FLOAT_EQ(animator->GetTime(), 0.5f);
    animator->SetClips({});
    EXPECT_FALSE(animator->IsPlaying()) << "a state can't name a clip that is not in the list";
    EXPECT_FALSE(animator->LoadSimulationState(state).has_value());
    animator->SetClips({Slide("Walk", 1, 0.0f, 10.0f)});
    ASSERT_TRUE(animator->LoadSimulationState(state).has_value());
    EXPECT_FLOAT_EQ(HandX(), 5.0f);

    // Where it was when it was attached, even if something moved it between two plays
    animator->Stop();
    EXPECT_FLOAT_EQ(HandX(), 7.0f);
    hand->GetPositionable()->SetLocalPosition({1.0f, 2.0f, 3.0f});
    ASSERT_TRUE(animator->ResetSimulationState().has_value());
    EXPECT_FALSE(animator->IsPlaying());
    animator->Play("Walk");
    animator->Step(0.0f);
    animator->Stop();
    EXPECT_FLOAT_EQ(HandX(), 7.0f);
    scene->Clear();
}

TEST_F(AnimatorTest, AStateHasWhatTheObjectsShowBesideWhatWasPlayedSince)
{
    animator->SetSimulated(true);
    animator->SetClips({Slide("Walk", 1, 0.0f, 10.0f), Slide("Run", 1, 100.0f, 200.0f)});
    animator->OnAttach();
    const auto save = [&]
    {
        std::vector<std::byte> state;
        animator->SaveSimulationState(state);
        return state;
    };
    animator->Play("Walk");
    const std::vector<std::byte> notStepped = save();
    animator->Step(0.0f);
    animator->Step(0.5f);
    ASSERT_EQ(HandX(), 5.0f);
    animator->Play("Run"); // as OnFixedUpdate does, after this tick's step
    const std::vector<std::byte> played = save();
    animator->Step(0.0f);
    ASSERT_EQ(HandX(), 100.0f);
    animator->StopLayer(0);
    animator->Step(0.0f);
    ASSERT_EQ(HandX(), 7.0f);

    ASSERT_TRUE(animator->LoadSimulationState(played).has_value());
    EXPECT_EQ(HandX(), 5.0f) << "Run shows from the next step on";
    EXPECT_EQ(animator->GetClip()->GetName(), "Run");
    EXPECT_EQ(save(), played);
    animator->Step(0.0f);
    EXPECT_EQ(HandX(), 100.0f);

    ASSERT_TRUE(animator->LoadSimulationState(notStepped).has_value());
    EXPECT_EQ(HandX(), 7.0f);
    EXPECT_EQ(save(), notStepped);
}

TEST_F(AnimatorTest, ASimulatedOnePlacesItsObjectsToTheBitWhereverTheyWereBefore)
{
    // It moves by less in a step than the setters of Positionable take for a change
    animator->SetSimulated(true);
    animator->SetClips({Slide("Breathe", 1, 0.0f, 1.0e-4f)});
    animator->Play("Breathe");
    animator->Step(0.0f);
    for (int i = 0; i < 20; ++i)
    {
        animator->Step(1.0f / 60.0f);
    }
    const float there = HandX();
    std::vector<std::byte> state;
    animator->SaveSimulationState(state);
    animator->Stop();
    ASSERT_TRUE(animator->LoadSimulationState(state).has_value());
    EXPECT_EQ(HandX(), there);
}

TEST_F(AnimatorTest, NoSettingMakesAStateThatCannotBeLoaded)
{
    animator->SetSimulated(true);
    const auto walk = Slide("Walk", 1, 0.0f, 10.0f);
    animator->SetClips({walk});
    const auto loads = [&]
    {
        std::vector<std::byte> state;
        animator->SaveSimulationState(state);
        return animator->LoadSimulationState(state).has_value();
    };
    for (const float fadeOut : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), -1.0f})
    {
        animator->Stop();
        animator->Play("Walk", {.loop = false, .fadeOut = fadeOut});
        animator->Step(0.0f);
        EXPECT_TRUE(loads()) << fadeOut;
        animator->Play("Walk", {.loop = false, .fadeOut = fadeOut}); // plays on
        EXPECT_TRUE(loads()) << fadeOut;
    }
    nlohmann::json file = animator->Serialize();
    file["_speed"] = -1.0f;
    animator->Deserialize(file, nullptr);
    animator->SetClips({walk}); // no asset of a project, so reading its reference did not find it again
    EXPECT_TRUE(loads()) << "a speed that a file has wrong";
}

TEST_F(AnimatorTest, EventsOfABlendComeOnceWhateverItsLengthRoundsTo)
{
    using Names = std::vector<std::string>;
    animator->SetClips({Slide("Walk", 1, 0.0f, 1.0f), Slide("Run", 1, 0.0f, 1.0f, 0.7f)});
    animator->AddEvent("Walk", 1.0f, "end");
    animator->AddEvent("Walk", 0.6f, "step");
    for (int percent = 0; percent < 50; ++percent)
    {
        animator->Stop();
        animator->PlayBlend({"Walk", "Run"}, {0.0f, 1.0f}, {.loop = false});
        animator->SetBlend(static_cast<float>(percent) / 100.0f);
        animator->Step(0.0f);
        Names sent;
        for (int i = 0; i < 100; ++i)
        {
            std::ranges::copy(animator->Step(1.0f / 60.0f), std::back_inserter(sent));
        }
        EXPECT_EQ(sent, (Names{"step", "end"})) << percent;

        // Round and round, both once in each
        animator->Stop();
        animator->PlayBlend({"Walk", "Run"}, {0.0f, 1.0f});
        animator->SetBlend(static_cast<float>(percent) / 100.0f);
        animator->Step(0.0f);
        sent.clear();
        for (int i = 0; i < 1000; ++i)
        {
            std::ranges::copy(animator->Step(1.0f / 60.0f), std::back_inserter(sent));
        }
        ASSERT_GE(sent.size(), 32u);
        for (std::size_t i = 0; i < sent.size(); ++i)
        {
            ASSERT_EQ(sent[i], i % 2 == 0 ? "step" : "end") << percent << ", " << i;
        }
    }
}

TEST_F(AnimatorTest, WhatTheNewClipDoesNotMoveGoesBackToWhereItWas)
{
    animator->Play(Slide("Arm", 0, 0.0f, 0.0f));
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(ArmX(), 0.0f);
    animator->Play(Slide("Hand", 1, 3.0f, 3.0f), {.fade = 1.0f});
    animator->Step(0.0f);
    animator->Step(0.5f);
    EXPECT_NEAR(ArmX(), 50.0f, 1e-3f);
    EXPECT_NEAR(HandX(), 5.0f, 1e-4f) << "half way from its own place to the clip's";
    animator->Step(0.5f);
    EXPECT_FLOAT_EQ(ArmX(), 100.0f);
    EXPECT_FLOAT_EQ(HandX(), 3.0f);
}

TEST_F(AnimatorTest, StopPutsEverythingBack)
{
    animator->Play(Slide("Arm", 0, 0.0f, 1.0f));
    animator->Step(0.0f);
    animator->Play(Slide("Hand", 1, 3.0f, 3.0f));
    animator->Step(0.0f);
    animator->Stop();
    EXPECT_FLOAT_EQ(ArmX(), 100.0f);
    EXPECT_FLOAT_EQ(arm->GetPositionable()->GetLocalPosition().y, 5.0f);
    EXPECT_FLOAT_EQ(HandX(), 7.0f);
    EXPECT_EQ(animator->GetClip(), nullptr);
    EXPECT_FALSE(animator->IsPlaying());
    animator->Step(1.0f);
    EXPECT_FLOAT_EQ(HandX(), 7.0f);
}

TEST_F(AnimatorTest, AnObjectThatIsGoneIsLeftOut)
{
    animator->Play(Slide("Hand", 1, 3.0f, 3.0f));
    animator->Step(0.0f);
    arm->RemoveChild(hand);
    hand.reset();
    animator->Step(0.1f);
    animator->Play(Slide("Other", 1, 4.0f, 4.0f));
    animator->Step(0.1f);
    animator->Stop();
}

TEST_F(AnimatorTest, AClipThatFindsNothingToMoveSaysSo)
{
    NodeTree other;
    other.nodes = {{"Tail", {}}};
    other.roots = {0};
    WarningCapture capture;
    EXPECT_TRUE(animator->Play(std::make_shared<AnimationClip>("Wag", 1.0f, std::vector{MoveX(0, {0.0f}, {1.0f})},
                                                               std::make_shared<const NodeTree>(std::move(other)))));
    EXPECT_EQ(capture.messages.size(), 1u);
    animator->Step(0.1f);
    EXPECT_FALSE(animator->Play("No such clip"));
    EXPECT_FALSE(animator->Play(std::shared_ptr<AnimationClip>{}));
    EXPECT_EQ(capture.messages.size(), 3u);
}

TEST_F(AnimatorTest, SiblingsWithOneNameAreTakenInOrder)
{
    const auto second = GameObject::Create("Arm");
    second->CreatePositionable();
    root->AddChild(second, false);
    NodeTree nodes;
    nodes.nodes = {{"Arm", {}}, {"Arm", {}}};
    nodes.roots = {0, 1};
    animator->Play(std::make_shared<AnimationClip>("Both", 1.0f, std::vector{MoveX(0, {0.0f}, {1.0f}), MoveX(1, {0.0f}, {2.0f})},
                                                   std::make_shared<const NodeTree>(std::move(nodes))));
    animator->Step(0.0f);
    EXPECT_FLOAT_EQ(ArmX(), 1.0f);
    EXPECT_FLOAT_EQ(second->GetPositionable()->GetLocalPosition().x, 2.0f);
}

TEST_F(AnimatorTest, AnInstantiatedModelHasAnAnimatorWithItsClips)
{
    const auto model = Rendering::Model::LoadFromMemory(GltfTest::SkinnedQuad().ToGlb());
    ASSERT_NE(model, nullptr);
    const auto instance = model->Instantiate();
    ASSERT_NE(instance, nullptr);
    auto *const own = instance->GetComponent<Animator>();
    ASSERT_NE(own, nullptr);
    ASSERT_EQ(own->GetClips().size(), 1u);
    ASSERT_TRUE(own->Play("Bend", {.loop = false}));
    own->Step(0.0f);
    own->Step(1.0f);
    const GameObject *const hip = instance->GetChildren()[1].get();
    ASSERT_EQ(hip->GetName(), "Hip");
    EXPECT_NEAR(hip->GetPositionable()->GetLocalPosition().y, 0.5f, 1e-5f);
    const Math::Quaternion turned = hip->GetChildren()[0]->GetPositionable()->GetLocalRotation();
    EXPECT_NEAR(turned.GetZ(), kHalfRoot, 1e-4f);
    EXPECT_NEAR(turned.GetW(), kHalfRoot, 1e-4f);

    const auto still = Rendering::Model::LoadFromMemory(GltfTest::TwoMaterialQuad().ToGlb());
    EXPECT_EQ(still->Instantiate()->GetComponent<Animator>(), nullptr) << "a model without animations gets none";
}

TEST_F(AnimatorTest, TheSceneMovesThemBeforeLateUpdateAndPlaysTheFirstClipAtTheStart)
{
    class Watcher final : public SerializableComponent
    {
    public:
        explicit Watcher(GameObject &gameObject) : SerializableComponent(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "Watcher"; }
        void OnUpdate() override { inUpdate = X(); }
        void OnLateUpdate() override { inLateUpdate = X(); }
        [[nodiscard]] float X() const { return GetGameObject().GetPositionable()->GetLocalPosition().x; }
        float inUpdate = 0.0f;
        float inLateUpdate = 0.0f;
    };
    const auto scene = Scene::Create("Animated");
    animator->SetClips({Slide("Reach", 1, 3.0f, 3.0f)});
    animator->SetPlayOnStart(true);
    auto *const watcher = hand->AddComponent<Watcher>();
    scene->AddRootGameObject(root);
    scene->ProcessAttachQueue();
    EXPECT_TRUE(animator->IsPlaying());
    scene->Update();
    scene->LateUpdate();
    EXPECT_FLOAT_EQ(watcher->inUpdate, 7.0f);
    EXPECT_FLOAT_EQ(watcher->inLateUpdate, 3.0f);

    root->SetActive(false);
    hand->GetPositionable()->SetLocalPosition({9.0f, 0.0f, 0.0f});
    scene->LateUpdate();
    EXPECT_FLOAT_EQ(HandX(), 9.0f) << "one that is not active moves nothing";
    scene->Clear();
}

TEST(AnimatorModuleTest, ABuildWithoutTheModuleKeepsTheSettingsAndPlaysNothing)
{
    const auto object = GameObject::Create("Root");
    auto *const animator = object->AddComponent<Animator>();
    animator->SetLoop(false);
    animator->SetSpeed(2.0f);
    const nlohmann::json saved = animator->Serialize();
    EXPECT_FALSE(saved.at("_loop").get<bool>());
    EXPECT_FLOAT_EQ(saved.at("_speed").get<float>(), 2.0f);
    if (!Animator::IsInBuild())
    {
        EXPECT_FALSE(animator->Play(Slide("Reach", 1, 0.0f, 1.0f)));
        animator->Step(1.0f);
        EXPECT_FALSE(animator->IsPlaying());
    }
}

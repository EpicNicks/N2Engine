// Easing curves and the tweens of a scene (docs/tweens.html), without Lua

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/SimulationClock.hpp"
#include "engine/Time.hpp"
#include "engine/Window.hpp"
#include "engine/common/Color.hpp"
#include "engine/config/ApplicationOptions.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/tween/Tweens.hpp"

using namespace N2Engine;
using namespace N2Engine::Tweening;

namespace
{
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInfinity = std::numeric_limits<float>::infinity();

    std::vector<Ease> EveryEase()
    {
        std::vector<Ease> all;
        for (int i = 0; i <= static_cast<int>(Ease::InOutBounce); ++i)
        {
            all.push_back(static_cast<Ease>(i));
        }
        return all;
    }
}

TEST(EasingTest, EveryCurveBeginsAtZeroAndEndsAtOneExactly)
{
    ASSERT_EQ(EveryEase().size(), 31u);
    for (const Ease ease : EveryEase())
    {
        const std::string name = nlohmann::json(ease).get<std::string>();
        EXPECT_EQ(ApplyEase(ease, 0.0f), 0.0f) << name;
        EXPECT_EQ(ApplyEase(ease, 1.0f), 1.0f) << name;
        EXPECT_EQ(ApplyEase(ease, -3.0f), 0.0f) << name;
        EXPECT_EQ(ApplyEase(ease, 7.0f), 1.0f) << name;
        EXPECT_EQ(ApplyEase(ease, kNaN), 0.0f) << name;
        EXPECT_EQ(ApplyEase(ease, kInfinity), 1.0f) << name;
        for (int i = 1; i < 100; ++i)
        {
            const float value = ApplyEase(ease, static_cast<float>(i) / 100.0f);
            EXPECT_TRUE(value > -0.5f && value < 1.5f) << name << " at " << i << ": " << value;
        }
    }
}

TEST(EasingTest, OutIsInTurnedRoundAndInOutIsBothHalves)
{
    for (int group = 0; group < 10; ++group)
    {
        const auto in = static_cast<Ease>(1 + 3 * group);
        const auto out = static_cast<Ease>(2 + 3 * group);
        const auto both = static_cast<Ease>(3 + 3 * group);
        for (const float t : {0.125f, 0.25f, 0.375f, 0.625f, 0.875f})
        {
            EXPECT_NEAR(ApplyEase(out, t), 1.0f - ApplyEase(in, 1.0f - t), 1.0e-5f) << group;
            const float half = t < 0.5f ? ApplyEase(in, 2.0f * t) / 2.0f : 0.5f + ApplyEase(out, 2.0f * t - 1.0f) / 2.0f;
            EXPECT_NEAR(ApplyEase(both, t), half, 1.0e-5f) << group;
        }
        EXPECT_FLOAT_EQ(ApplyEase(both, 0.5f), 0.5f) << group;
    }
}

TEST(EasingTest, KnownValues)
{
    EXPECT_FLOAT_EQ(ApplyEase(Ease::Linear, 0.3f), 0.3f);
    EXPECT_FLOAT_EQ(ApplyEase(Ease::InQuad, 0.5f), 0.25f);
    EXPECT_FLOAT_EQ(ApplyEase(Ease::OutQuad, 0.5f), 0.75f);
    EXPECT_FLOAT_EQ(ApplyEase(Ease::InCubic, 0.5f), 0.125f);
    EXPECT_FLOAT_EQ(ApplyEase(Ease::InExpo, 0.5f), 0.03125f);
    EXPECT_NEAR(ApplyEase(Ease::InSine, 0.5f), 0.29289322f, 1.0e-6f);
    EXPECT_NEAR(ApplyEase(Ease::InCirc, 0.6f), 0.2f, 1.0e-6f);
    EXPECT_LT(ApplyEase(Ease::InBack, 0.3f), 0.0f) << "it swings back first";
    EXPECT_GT(ApplyEase(Ease::OutBack, 0.7f), 1.0f);
    EXPECT_GT(ApplyEase(Ease::OutElastic, 0.15f), 1.0f);
    EXPECT_NEAR(ApplyEase(Ease::OutBounce, 1.0f / 2.75f), 1.0f, 1.0e-5f) << "the first time it lands";
}

TEST(EasingTest, InterpolateMeetsBothEndsExactlyAndGoesBeyondThem)
{
    EXPECT_EQ(Interpolate(0.1, 0.7, 1.0f), 0.7);
    EXPECT_EQ(Interpolate(0.1, 0.7, 0.0f), 0.1);
    EXPECT_DOUBLE_EQ(Interpolate(10.0, 20.0, 1.5f), 25.0);
    const Math::Vector3 middle = Interpolate(Math::Vector3(0, 2, 4), Math::Vector3(4, 2, 0), 0.25f);
    EXPECT_FLOAT_EQ(middle.x, 1.0f);
    EXPECT_FLOAT_EQ(middle.y, 2.0f);
    EXPECT_FLOAT_EQ(middle.z, 3.0f);
    const Common::Color color = Interpolate(Common::Color(1, 0, 0, 1), Common::Color(0, 0, 1, 0), 0.5f);
    EXPECT_FLOAT_EQ(color.r, 0.5f);
    EXPECT_FLOAT_EQ(color.b, 0.5f);
    EXPECT_FLOAT_EQ(color.a, 0.5f);
    const Math::Quaternion quarter = Interpolate(Math::Quaternion::Identity,
                                                 Math::Quaternion::FromAxisAngle(Math::Vector3(0, 0, 1), 1.0f), 0.5f);
    EXPECT_NEAR(quarter.GetZ(), std::sin(0.25f), 1.0e-5f);
}

class TweensTest : public ::testing::Test
{
protected:
    std::unique_ptr<Scene> _scene = Scene::Create("Tweens");
    GameObject::Ptr _object = GameObject::Create("Moved");
    std::vector<float> _seen;
    int _completed = 0;

    void SetUp() override { _scene->AddRootGameObject(_object); }

    TweenHandle Start(const TweenSettings &settings)
    {
        auto started = _scene->GetTweens().Start(
            *_object, settings,
            [this](GameObject &, const float progress)
            {
                _seen.push_back(progress);
                return true;
            },
            [this] { ++_completed; });
        EXPECT_TRUE(started.has_value()) << started.error();
        return started.value_or(TweenHandle{});
    }

    static TweenSettings Lasting(const float duration, const int loops = 1, const bool yoyo = false)
    {
        TweenSettings settings;
        settings.duration = duration;
        settings.loops = loops;
        settings.yoyo = yoyo;
        return settings;
    }

    void Advance(const std::initializer_list<float> frames)
    {
        for (const float seconds : frames)
        {
            _scene->GetTweens().Advance(seconds);
        }
    }

    std::string WhatIsWrongWith(const TweenSettings &settings)
    {
        const auto started = _scene->GetTweens().Start(*_object, settings, [](GameObject &, float) { return true; });
        return started ? std::string() : started.error();
    }
};

TEST_F(TweensTest, ReachesTheEndOnceAndCompletesOnce)
{
    const TweenHandle tween = Start(Lasting(1.0f));
    EXPECT_TRUE(_seen.empty()) << "nothing happens before the next frame";
    EXPECT_TRUE(tween.IsRunning());
    Advance({0.25f, 0.25f, 0.25f, 0.5f, 0.25f});
    EXPECT_EQ(_seen, (std::vector<float>{0.25f, 0.5f, 0.75f, 1.0f}));
    EXPECT_EQ(_completed, 1);
    EXPECT_FALSE(tween.IsRunning());
    EXPECT_EQ(_scene->GetTweens().Count(), 0u);
}

TEST_F(TweensTest, WaitsForItsDelayAndKeepsWhatIsLeftOfTheFrame)
{
    TweenSettings settings = Lasting(1.0f);
    settings.delay = 0.5f;
    const TweenHandle tween = Start(settings);
    Advance({0.25f});
    EXPECT_TRUE(_seen.empty());
    EXPECT_TRUE(tween.IsRunning());
    Advance({0.5f});
    EXPECT_EQ(_seen, std::vector<float>{0.25f});
}

TEST_F(TweensTest, ADurationOfZeroSetsTheEndInTheNextFrame)
{
    Start(Lasting(0.0f));
    Start(Lasting(0.0f, 4, true));
    Advance({0.0f});
    EXPECT_EQ(_seen, (std::vector<float>{1.0f, 0.0f})) << "there and back twice ends at the beginning";
    EXPECT_EQ(_completed, 2);
}

TEST_F(TweensTest, LoopsBeginAnewAndAYoyoTurnsRound)
{
    Start(Lasting(1.0f, 2));
    Advance({0.75f, 0.5f, 0.5f, 0.5f});
    EXPECT_EQ(_seen, (std::vector<float>{0.75f, 0.25f, 0.75f, 1.0f}));
    EXPECT_EQ(_completed, 1);
    _seen.clear();
    Start(Lasting(1.0f, 2, true));
    Advance({0.75f, 0.5f, 0.5f, 0.5f});
    EXPECT_EQ(_seen, (std::vector<float>{0.75f, 0.75f, 0.25f, 0.0f}));
    EXPECT_EQ(_completed, 2);
}

TEST_F(TweensTest, AFrameThatIsTooLongEndsItAndAnEndlessOneSkipsPlays)
{
    Start(Lasting(0.5f, 3));
    Advance({1000.0f});
    EXPECT_EQ(_seen, std::vector<float>{1.0f}) << "the end is set once";
    EXPECT_EQ(_completed, 1);
    _seen.clear();
    const TweenHandle endless = Start(Lasting(1.0f, TweenSettings::kEndless, true));
    Advance({1000001.25f, 1.0e30f, 0.0f});
    ASSERT_EQ(_seen.size(), 3u);
    EXPECT_FLOAT_EQ(_seen[0], 0.75f) << "an odd play goes backwards";
    EXPECT_TRUE(_seen[1] >= 0.0f && _seen[1] <= 1.0f);
    EXPECT_EQ(_completed, 1);
    EXPECT_TRUE(endless.IsRunning());
    _scene->GetTweens().Clear();
    EXPECT_FALSE(endless.IsRunning());
}

TEST_F(TweensTest, ATinyDurationIsOverAtOnceAndDoesNotCountItsPlays)
{
    Start(Lasting(std::numeric_limits<float>::denorm_min(), 1000000));
    const TweenHandle endless = Start(Lasting(std::numeric_limits<float>::denorm_min(), TweenSettings::kEndless));
    Advance({1.0f});
    EXPECT_EQ(_completed, 1);
    ASSERT_EQ(_seen.size(), 2u);
    EXPECT_TRUE(_seen[1] >= 0.0f && _seen[1] <= 1.0f);
    EXPECT_TRUE(endless.IsRunning());
}

TEST_F(TweensTest, ATimeThatIsNotOneCountsAsNone)
{
    Start(Lasting(1.0f));
    Advance({0.5f, kNaN, -10.0f, kInfinity});
    EXPECT_EQ(_seen, (std::vector<float>{0.5f, 0.5f, 0.5f, 0.5f}));
}

TEST_F(TweensTest, SettingsThatMakeNoSenseAreRefused)
{
    EXPECT_NE(WhatIsWrongWith(Lasting(-1.0f)).find("duration"), std::string::npos);
    EXPECT_NE(WhatIsWrongWith(Lasting(kNaN)).find("duration"), std::string::npos);
    EXPECT_NE(WhatIsWrongWith(Lasting(kInfinity)).find("duration"), std::string::npos);
    TweenSettings settings = Lasting(1.0f);
    settings.delay = kNaN;
    EXPECT_NE(WhatIsWrongWith(settings).find("delay"), std::string::npos);
    EXPECT_NE(WhatIsWrongWith(Lasting(1.0f, 0)).find("loops"), std::string::npos);
    EXPECT_NE(WhatIsWrongWith(Lasting(1.0f, -2)).find("loops"), std::string::npos);
    EXPECT_NE(WhatIsWrongWith(Lasting(0.0f, TweenSettings::kEndless)).find("duration above 0"), std::string::npos);
    EXPECT_EQ(_scene->GetTweens().Count(), 0u);

    const auto elsewhere = GameObject::Create("Elsewhere");
    EXPECT_FALSE(_scene->GetTweens().Start(*elsewhere, Lasting(1.0f), [](GameObject &, float) { return true; }));
}

TEST_F(TweensTest, StopLeavesTheValueAndCompletesNothing)
{
    const TweenHandle first = Start(Lasting(1.0f));
    const TweenHandle second = Start(Lasting(1.0f));
    Advance({0.25f});
    first.Stop();
    first.Stop();
    EXPECT_FALSE(first.IsRunning());
    Advance({0.25f});
    EXPECT_EQ(_seen, (std::vector<float>{0.25f, 0.25f, 0.5f}));
    TweenHandle{}.Stop(); // of nothing
    second.Stop();
    Advance({5.0f});
    EXPECT_EQ(_completed, 0);
}

TEST_F(TweensTest, StopAllIsForOneObject)
{
    const auto child = GameObject::Create("Child");
    _object->AddChild(child);
    const TweenHandle ofParent = Start(Lasting(1.0f));
    const auto ofChild = _scene->GetTweens().Start(*child, Lasting(1.0f), [](GameObject &, float) { return true; });
    ASSERT_TRUE(ofChild.has_value());
    _scene->GetTweens().StopAll(*_object);
    EXPECT_FALSE(ofParent.IsRunning());
    EXPECT_TRUE(ofChild->IsRunning());
}

TEST_F(TweensTest, AnInactiveObjectHoldsItsTweens)
{
    const TweenHandle tween = Start(Lasting(1.0f));
    Advance({0.25f});
    _object->SetActive(false);
    Advance({10.0f});
    EXPECT_TRUE(tween.IsRunning());
    _object->SetActive(true);
    Advance({0.25f});
    EXPECT_EQ(_seen, (std::vector<float>{0.25f, 0.5f}));
}

TEST_F(TweensTest, EndsWithoutAWordWhenItsObjectGoes)
{
    const TweenHandle destroyed = Start(Lasting(1.0f));
    _object->Destroy();
    _scene->ProcessDestroyed();
    Advance({0.5f});
    EXPECT_FALSE(destroyed.IsRunning());
    EXPECT_TRUE(_seen.empty());

    _object = GameObject::Create("Taken");
    _scene->AddRootGameObject(_object);
    const TweenHandle taken = Start(Lasting(1.0f));
    _scene->RemoveRootGameObject(_object);
    Advance({0.5f});
    EXPECT_FALSE(taken.IsRunning());

    _object = GameObject::Create("Cleared");
    _scene->AddRootGameObject(_object);
    const TweenHandle cleared = Start(Lasting(1.0f));
    _scene->Clear();
    EXPECT_FALSE(cleared.IsRunning());
    EXPECT_TRUE(_seen.empty());
    EXPECT_EQ(_completed, 0);
}

TEST_F(TweensTest, AHandleOutlivesTheScene)
{
    const TweenHandle tween = Start(Lasting(1.0f));
    _scene.reset();
    EXPECT_FALSE(tween.IsRunning());
    tween.Stop();
}

TEST_F(TweensTest, ACallbackThatThrowsEndsItsTweenOnly)
{
    int errors = 0;
    const auto subscription = Logger::logEvent += [&](const std::string_view message, const Logger::LogLevel level)
    { errors += level == Logger::LogLevel::Error && message.find("boom") != std::string_view::npos ? 1 : 0; };
    Tweens &tweens = _scene->GetTweens();
    const auto broken = tweens.Start(*_object, Lasting(1.0f), [](GameObject &, float) -> bool { throw std::runtime_error("boom"); });
    const auto brokenEnd = tweens.Start(*_object, Lasting(0.0f), [](GameObject &, float) { return true; },
                                        [] { throw std::runtime_error("boom"); });
    const TweenHandle other = Start(Lasting(1.0f));
    Advance({0.25f, 0.25f});
    Logger::logEvent -= subscription;
    EXPECT_EQ(errors, 2);
    EXPECT_FALSE(broken->IsRunning());
    EXPECT_FALSE(brokenEnd->IsRunning());
    EXPECT_TRUE(other.IsRunning());
    EXPECT_EQ(_seen, (std::vector<float>{0.25f, 0.5f}));
}

TEST_F(TweensTest, ACallbackCanStartStopAndAdvance)
{
    Tweens &tweens = _scene->GetTweens();
    TweenHandle self;
    int completed = 0;
    self = *tweens.Start(
        *_object, Lasting(0.0f),
        [&](GameObject &, float)
        {
            self.Stop();
            return true;
        },
        [&] { ++completed; });
    // Many, so that the list has to grow while it is gone through
    int started = 0;
    ASSERT_TRUE(tweens.Start(*_object, Lasting(0.0f), [](GameObject &, float) { return true; },
                             [&]
                             {
                                 for (int i = 0; i < 100; ++i)
                                 {
                                     Start(Lasting(1.0f));
                                     ++started;
                                 }
                                 _scene->GetTweens().Advance(1.0f); // a pass is under way: nothing
                             }));
    Advance({0.5f});
    EXPECT_EQ(completed, 0) << "it stopped itself, so it has not completed";
    EXPECT_EQ(started, 100);
    EXPECT_TRUE(_seen.empty()) << "a new one counts from the next frame";
    Advance({0.5f});
    EXPECT_EQ(_seen, std::vector<float>(100, 0.5f));

    ASSERT_TRUE(tweens.Start(*_object, Lasting(0.0f), [this](GameObject &, float)
    {
        _scene->GetTweens().Clear();
        return true;
    }, [&] { ++completed; }));
    Advance({0.1f});
    EXPECT_EQ(completed, 0);
    EXPECT_EQ(tweens.Count(), 0u);
}

// Through Application::Tick, on a headless software window as ApplicationTickTest runs it: when in a frame, and by which time
TEST(TweenFrameTest, ATweenCountsScaledTimeFromTheFrameAfterItWasStarted)
{
    Config::ApplicationOptions options;
    options.renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
    options.isHeadless = true;
    Application &app = Application::GetInstance();
    ASSERT_TRUE(app.GetWindow().InitWindow(options)) << app.GetWindow().GetInitError();
    app.Set3DPhysicsBackend(nullptr);
    SceneManager::AddScene(Scene::Create("TweenFrames"), true);
    SceneManager::ProcessAnyPendingSceneChange();
    Scene *const scene = SceneManager::GetCurScene();
    const auto frame = [&app](const double seconds)
    {
        TickOptions tick;
        tick.render = false;
        tick.pollEvents = false;
        tick.deltaSeconds = seconds;
        app.Tick(tick);
    };

    const auto object = GameObject::Create("Moved");
    scene->AddRootGameObject(object);
    std::vector<float> seen;
    TweenSettings settings;
    settings.duration = 1.0f;
    ASSERT_TRUE(scene->GetTweens().Start(*object, settings, [&](GameObject &, const float progress)
    {
        seen.push_back(progress);
        return true;
    }));
    Time::SetTimeScale(0.5f);
    frame(0.5);
    Time::SetTimeScale(0.0f);
    frame(0.5);
    Time::SetTimeScale(1.0f);
    frame(0.25);
    EXPECT_EQ(seen, (std::vector<float>{0.25f, 0.25f, 0.5f}));

    app.GetSimulationClock().Reset();
    frame(0.0); // other tests rely on the engine's clock standing still
    app.GetWindow().Shutdown();
}

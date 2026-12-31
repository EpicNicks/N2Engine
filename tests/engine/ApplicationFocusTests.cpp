#include <gtest/gtest.h>

#include <chrono>
#include <format>
#include <string>
#include <vector>

#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Window.hpp"
#include "engine/config/ApplicationOptions.hpp"
#include "engine/input/Rumble.hpp"
#include "engine/platform/PlatformHost.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"

// Application::IsFocused and Component::OnApplicationFocus (issue #609; docs/platform.html#focus), on the headless backend,
// which reports the focus it is told; and Application::GetSafeAreaInsets and Component::OnSafeAreaChanged (docs/platform.html
// #safe-area) in the same way
using namespace N2Engine;

namespace
{
    std::vector<std::string> g_calls;

    class FocusProbe final : public Component
    {
    public:
        explicit FocusProbe(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "ApplicationFocusTest_Probe"; }
        void OnUpdate() override { g_calls.emplace_back("update"); }
        void OnApplicationFocus(const bool focused) override { g_calls.emplace_back(focused ? "gained" : "lost"); }
        void OnSafeAreaChanged(const int left, const int top, const int right, const int bottom) override
        {
            g_calls.push_back(std::format("safe area {} {} {} {}", left, top, right, bottom));
        }
    };

    class ApplicationFocusTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Config::ApplicationOptions options;
            options.renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
            options.isHeadless = true;
            Window &window = Application::GetInstance().GetWindow();
            ASSERT_TRUE(window.InitWindow(options)) << window.GetInitError();
            Application::GetInstance().Set3DPhysicsBackend(nullptr);
            SceneManager::AddScene(Scene::Create("ApplicationFocusTest_" + std::to_string(++sceneCounter)), true);
            SceneManager::ProcessAnyPendingSceneChange();
            object = GameObject::Create("Probe");
            SceneManager::GetCurSceneRef().AddRootGameObject(object);
            object->AddComponent<FocusProbe>();
            Tick();
            g_calls.clear();
        }

        void TearDown() override
        {
            Report(true);
            ReportInsets({});
            Tick();
            object.reset();
            SceneManager::AddScene(Scene::Create("ApplicationFocusTest_Empty_" + std::to_string(++sceneCounter)), true);
            SceneManager::ProcessAnyPendingSceneChange();
            Application::GetInstance().GetWindow().Shutdown();
        }

        static void Report(const bool focused)
        {
            EXPECT_TRUE(Platform::SetReportedFocus(*Application::GetInstance().GetWindow().GetPlatformHost(), focused));
        }

        static void ReportInsets(const Platform::SafeAreaInsets &insets)
        {
            EXPECT_TRUE(Platform::SetReportedInsets(*Application::GetInstance().GetWindow().GetPlatformHost(), insets));
        }

        static void Tick(const bool pollEvents = true)
        {
            TickOptions options;
            options.pollEvents = pollEvents;
            options.render = false;
            options.deltaSeconds = 0.0; // the engine's clock stands still for the other tests of this program
            Application::GetInstance().Tick(options);
        }

        GameObject::Ptr object;
        static inline int sceneCounter = 0;
    };
}

TEST_F(ApplicationFocusTest, AChangeIsSentOnceBeforeTheUpdate)
{
    EXPECT_TRUE(Application::GetInstance().IsFocused());
    Report(false);
    Tick();
    EXPECT_FALSE(Application::GetInstance().IsFocused());
    Tick();
    Report(true);
    Tick();
    EXPECT_TRUE(Application::GetInstance().IsFocused());
    EXPECT_EQ(g_calls, (std::vector<std::string>{"lost", "update", "update", "gained", "update"}));
}

TEST_F(ApplicationFocusTest, AFrameWithoutTheWindowsEventsDoesNotAsk)
{
    Report(false);
    Tick(false);
    EXPECT_TRUE(Application::GetInstance().IsFocused());
    EXPECT_EQ(g_calls, std::vector<std::string>{"update"});
}

TEST_F(ApplicationFocusTest, APausedAppHearsOfItWithoutAFrame)
{
    Platform::IPlatformHost &host = *Application::GetInstance().GetWindow().GetPlatformHost();
    Report(false);
    EXPECT_TRUE(Platform::PostLifecycleEvent(host, Platform::LifecycleEvent::Paused));
    EXPECT_FALSE(Application::GetInstance().IsFocused());
    Report(true);
    EXPECT_TRUE(Platform::PostLifecycleEvent(host, Platform::LifecycleEvent::Resumed));
    EXPECT_EQ(g_calls, (std::vector<std::string>{"lost", "gained"}));
}

TEST_F(ApplicationFocusTest, APausedAppStopsEveryRumble)
{
    struct Output final : Input::RumbleOutput
    {
        bool Set(int, const float low, const float high) override
        {
            on = low > 0.0f || high > 0.0f;
            return true;
        }
        bool on = false;
    } output;
    Input::RumbleOutput *const previous = Input::Rumble::SetOutput(&output);
    EXPECT_TRUE(Input::Rumble::Start(0, 1.0f, 1.0f, 0.5));
    EXPECT_TRUE(output.on);
    Platform::IPlatformHost &host = *Application::GetInstance().GetWindow().GetPlatformHost();
    EXPECT_TRUE(Platform::PostLifecycleEvent(host, Platform::LifecycleEvent::Paused));
    EXPECT_FALSE(output.on) << "no frame comes to end a timed one";
    EXPECT_FALSE(Input::Rumble::IsActive(0));
    EXPECT_TRUE(Platform::PostLifecycleEvent(host, Platform::LifecycleEvent::Resumed));
    EXPECT_FALSE(output.on);
    Input::Rumble::SetOutput(previous);
}

TEST_F(ApplicationFocusTest, AnInactiveObjectIsNotTold)
{
    object->SetActive(false);
    Report(false);
    Tick();
    EXPECT_TRUE(g_calls.empty());
    EXPECT_FALSE(Application::GetInstance().IsFocused()) << "it can ask when it is active again";
}

TEST_F(ApplicationFocusTest, ASafeAreaThatComesLateIsSentOnceBeforeTheUpdate)
{
    // As on Android 16: zeros at first, the real ones some frames later, others once the device has turned
    EXPECT_EQ(Application::GetInstance().GetSafeAreaInsets(), Platform::SafeAreaInsets{});
    Tick();
    const Platform::SafeAreaInsets upright{0, 96, 0, 48};
    ReportInsets(upright);
    EXPECT_EQ(Application::GetInstance().GetSafeAreaInsets(), upright) << "it is known before the frame that tells of it";
    Tick(false);
    Tick();
    Tick();
    ReportInsets({96, 0, 48, 0});
    Tick();
    EXPECT_EQ(g_calls, (std::vector<std::string>{"update", "update", "safe area 0 96 0 48", "update", "update",
                                                 "safe area 96 0 48 0", "update"}))
        << "the second frame did not ask the platform";
}

TEST_F(ApplicationFocusTest, AMaximumFrameRateNeverWaitsWithoutAWindow)
{
    Application &application = Application::GetInstance();
    Window &window = application.GetWindow();
    ASSERT_TRUE(window.IsWindowless());
    application.SetMaxFrameRate(5);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i)
    {
        application.WaitForFrame();
    }
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1)) << "20 frames at 5 a second would be 4 s";
    application.SetMaxFrameRate(0);
}

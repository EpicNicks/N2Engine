// What a plugin asks of its host besides registering things (issue #627; docs/scripting-lua.html#native-plugins-settings):
// the game's settings for it, events for scripts from any thread, and the platform's objects. The plugin is linked in, so
// these run on every platform. A loaded plugin stays loaded, so every test copes with running after any other.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <n2plugin.h>
#include <n2plugin.hpp>
#include <profiler/Profiler.hpp>

#include "engine/Application.hpp"
#include "engine/GameObject.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Time.hpp"
#include "engine/io/ProjectFile.hpp"
#include "engine/plugins/PluginEvents.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/ProjectPlugins.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/ScriptCallback.hpp"
#endif

using namespace N2Engine;
using Plugins::Plugin;
using Plugins::PluginRegistry;
#ifdef N2ENGINE_SCRIPTING_ENABLED
using Scripting::LuaRuntime;
#endif
namespace PluginEvents = Plugins::PluginEvents;

namespace
{
    const n2_host *g_host = nullptr;
    std::string g_settingAtStart;

    int OwnOff(void *, const n2_value *, std::uint32_t, n2_value *result, char *, std::uint32_t)
    {
        result->type = N2_TYPE_INT;
        result->as.integer = 7;
        return 0;
    }

    int Talker(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "talker";
        g_host = host;
        const char *setting = host->get_setting(host->context, "appId");
        g_settingAtStart = setting != nullptr ? setting : "(not set)";
        return 0;
    }

    int HasAnOffOfItsOwn(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "ownoff";
        return host->register_function(host->context, "Off", &OwnOff, nullptr);
    }

    int Post(const char *name, const std::string_view data = {})
    {
        return g_host->post_event(g_host->context, name, data.data(), static_cast<std::uint32_t>(data.size()));
    }

#ifdef N2ENGINE_SCRIPTING_ENABLED
    std::string RunLua(const std::string &source)
    {
        const sol::protected_function_result result = LuaRuntime::Instance().RunChunk(source, "plugin-host-test");
        if (!result.valid())
        {
            return "error: " + LuaRuntime::ErrorText(result);
        }
        return result.get<std::string>();
    }
#endif

    /// The lines logged while it lives, from every thread
    class LogCapture
    {
    public:
        LogCapture() { _id = Logger::logEvent += [this](const std::string_view line, Logger::LogLevel) { lines.emplace_back(line); }; }
        ~LogCapture() { Logger::logEvent -= _id; }
        LogCapture(const LogCapture &) = delete;
        LogCapture &operator=(const LogCapture &) = delete;

        [[nodiscard]] std::size_t Count(const std::string_view text) const
        {
            return static_cast<std::size_t>(std::ranges::count_if(
                lines, [text](const std::string &line) { return line.find(text) != std::string::npos; }));
        }

        std::vector<std::string> lines; // written under the Logger's lock

    private:
        std::size_t _id = 0;
    };

    class PluginHostFunctionTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
#ifdef N2ENGINE_SCRIPTING_ENABLED
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
#endif
            if (PluginRegistry::Instance().Find("talker") == nullptr)
            {
                const auto loaded = PluginRegistry::Instance().Register(&Talker, "talker", {{"appId", "app-1"}, {"empty", ""}});
                ASSERT_TRUE(loaded.has_value()) << loaded.error();
                ASSERT_TRUE(PluginRegistry::Instance().Register(&HasAnOffOfItsOwn).has_value());
            }
        }

        void SetUp() override
        {
            PluginEvents::Close(); // whatever another test left
            PluginEvents::Open();
            _plugin = PluginRegistry::Instance().Find("talker");
            ASSERT_NE(_plugin, nullptr);
        }

        void TearDown() override
        {
            PluginEvents::Close();
            PluginEvents::Open();
        }

        const Plugin *_plugin = nullptr;
    };

    int g_readyCalls = 0;

    /// Subscribes in OnAttach, where a script does
    class Listener final : public Component
    {
    public:
        explicit Listener(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "PluginHostFunctionTest_Listener"; }
        void OnAttach() override
        {
            PluginEvents::Subscribe(PluginRegistry::Instance().Find("talker"), "ready", [](std::string_view) { ++g_readyCalls; });
        }
    };

    IO::ProjectFile ProjectWithBuild(const std::string_view build)
    {
        IO::ProjectFile project;
        project.unknownKeys["build"] = nlohmann::json::parse(build);
        return project;
    }
}

// ----- settings -----

TEST_F(PluginHostFunctionTest, APluginReadsItsSettingsFromTheEntryFunctionOn)
{
    EXPECT_NE(g_host->engine_features & N2_FEATURE_SETTINGS, 0u);
    EXPECT_EQ(g_settingAtStart, "app-1");
    const char *first = g_host->get_setting(g_host->context, "appId");
    ASSERT_NE(first, nullptr);
    EXPECT_STREQ(first, "app-1");
    EXPECT_EQ(g_host->get_setting(g_host->context, "appId"), first) << "the plugin may keep the address";
    // Empty is a value, and not set is none
    ASSERT_NE(g_host->get_setting(g_host->context, "empty"), nullptr);
    EXPECT_STREQ(g_host->get_setting(g_host->context, "empty"), "");
    EXPECT_EQ(g_host->get_setting(g_host->context, "absent"), nullptr);
    EXPECT_EQ(g_host->get_setting(g_host->context, nullptr), nullptr);
}

TEST_F(PluginHostFunctionTest, TheTargetsValueWinsAndAPackageSaysWhichTargetItIsFor)
{
    const IO::ProjectFile project = ProjectWithBuild(R"({
        "pluginSettings": {"ads": {"id": "shared", "note": "n"}, "other": {"id": "x"}},
        "targets": {"my-steam": {"pluginSettings": {"ads": {"id": "steam"}}}}
    })");
    EXPECT_EQ(Plugins::ReadPluginSettings(project, "ads", "my-steam"),
              (Plugins::PluginSettings{{"id", "steam"}, {"note", "n"}}));
    EXPECT_EQ(Plugins::ReadPluginSettings(project, "ads", "web"), (Plugins::PluginSettings{{"id", "shared"}, {"note", "n"}}));
    EXPECT_TRUE(Plugins::ReadPluginSettings(project, "absent", "web").empty());
    EXPECT_TRUE(Plugins::ReadPluginSettings(IO::ProjectFile{}, "ads", "web").empty());

    // The system's own target, until n2build names another
    constexpr std::array systems = {"windows", "linux", "macos", "android", "ios", "web"};
    EXPECT_NE(std::ranges::find(systems, Plugins::PluginSettingsTarget(project)), systems.end());
    EXPECT_EQ(Plugins::PluginSettingsTarget(ProjectWithBuild(R"({"packagedTarget": "my-steam"})")), "my-steam");
}

TEST_F(PluginHostFunctionTest, ASettingThatIsNoTextIsLeftOutWithAWarning)
{
    const LogCapture log;
    const auto settings = Plugins::ReadPluginSettings(
        ProjectWithBuild(R"({"pluginSettings": {"ads": {"number": 3, "zero": "a\u0000b", "text": "t"}}})"), "ads", "web");
    EXPECT_EQ(settings, (Plugins::PluginSettings{{"text", "t"}}));
    EXPECT_EQ(log.Count("is not text and is left out"), 2u);
    // A shape that is no object at all is as if it were not there
    EXPECT_TRUE(Plugins::ReadPluginSettings(ProjectWithBuild(R"({"pluginSettings": 3, "targets": "x"})"), "ads", "web").empty());
}

TEST_F(PluginHostFunctionTest, AGameGivesItsPluginsItsSettings)
{
    static std::string seen;
    const auto start = [](N2_PLUGIN_ENTRY_PARAMETERS) -> int
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "listed-with-settings";
        const char *value = host->get_setting(host->context, "id");
        seen = value != nullptr ? value : "(not set)";
        return 0;
    };
    if (PluginRegistry::Instance().Find("listed-with-settings") != nullptr)
    {
        GTEST_SKIP() << "loaded by an earlier run of this test in the process";
    }
    const std::array linked = {Plugins::LinkedPlugin{"listed-with-settings", start}};
    const auto report = Plugins::LoadGamePlugins(
        ProjectWithBuild(R"({"plugins": ["listed-with-settings"],
                             "pluginSettings": {"listed-with-settings": {"id": "from the game"}}})"),
        {.linked = linked});
    EXPECT_EQ(report.loaded.size(), 1u);
    EXPECT_EQ(seen, "from the game");
}

// ----- events -----

TEST_F(PluginHostFunctionTest, EventsArriveInOrderAndWhatACallbackPostsComesNextTime)
{
    std::string got;
    PluginEvents::Subscribe(_plugin, "a", [&got](const std::string_view data)
    {
        got += "a:" + std::string(data) + " ";
        if (data == "1")
        {
            EXPECT_EQ(Post("a", "again"), 0);
        }
    });
    PluginEvents::Subscribe(_plugin, "b", [&got](const std::string_view data) { got += "b:" + std::string(data) + " "; });
    EXPECT_EQ(Post("a", "1"), 0);
    EXPECT_EQ(Post("b"), 0);
    EXPECT_EQ(Post("nobody"), 0);
    EXPECT_EQ(Post("a", std::string_view("\0x", 2)), 0);
    EXPECT_EQ(got, "") << "nothing runs inside a post";
    PluginEvents::Deliver();
    EXPECT_EQ(got, std::string("a:1 b: a:") + std::string("\0x", 2) + " ");
    got.clear();
    PluginEvents::Deliver();
    EXPECT_EQ(got, "a:again ");
    got.clear();
    PluginEvents::Deliver();
    EXPECT_EQ(got, "");
}

TEST_F(PluginHostFunctionTest, APostIsRefusedAtItsLimitsAndTheFirstRefusalIsLogged)
{
    const LogCapture log;
    EXPECT_NE(Post(""), 0);
    EXPECT_NE(Post("2a"), 0);
    EXPECT_NE(Post("a b"), 0);
    EXPECT_NE(g_host->post_event(g_host->context, nullptr, nullptr, 0), 0);
    EXPECT_NE(g_host->post_event(nullptr, "a", nullptr, 0), 0);
    EXPECT_NE(g_host->post_event(g_host->context, "a", nullptr, 1), 0);
    EXPECT_NE(Post(std::string(65, 'a').c_str()), 0);
    EXPECT_EQ(Post(std::string(64, 'a').c_str()), 0);
    EXPECT_LE(log.Count("an event is refused"), 1u) << "once for a plugin in a process";

    const std::string most(PluginEvents::MaxEventBytes, 'x');
    EXPECT_NE(Post("a", most + "x"), 0);
    for (std::size_t bytes = 0; bytes + most.size() <= PluginEvents::MaxWaitingBytes; bytes += most.size())
    {
        ASSERT_EQ(Post("a", most), 0) << bytes;
    }
    EXPECT_NE(Post("a", "x"), 0);
    EXPECT_EQ(Post("a"), 0) << "no data, so it still fits";

    PluginEvents::Deliver(); // makes room
    for (std::size_t i = 0; i < PluginEvents::MaxWaitingEvents; ++i)
    {
        ASSERT_EQ(Post("a"), 0) << i;
    }
    EXPECT_NE(Post("a"), 0);
    PluginEvents::Deliver();
    EXPECT_EQ(Post("a"), 0);
}

TEST_F(PluginHostFunctionTest, OtherThreadsPostAndLog)
{
#ifdef N2ENGINE_PLATFORM_WEB
    GTEST_SKIP() << "no threads in this build";
#else
    constexpr int Threads = 4;
    constexpr int Each = 100;
    std::vector<std::string> got;
    PluginEvents::Subscribe(_plugin, "tick", [&got](const std::string_view data) { got.emplace_back(data); });
    const LogCapture log;
    {
        const n2::AnyThread any(*g_host);
        std::vector<std::thread> threads;
        for (int t = 0; t < Threads; ++t)
        {
            threads.emplace_back([any, t]
            {
                for (int i = 0; i < Each; ++i)
                {
                    EXPECT_TRUE(any.Post("tick", std::to_string(t * 1000 + i)));
                }
                any.Log(N2_LOG_WARN, "from a thread");
            });
        }
        for (std::thread &thread : threads)
        {
            thread.join();
        }
    }
    PluginEvents::Deliver();
    ASSERT_EQ(got.size(), static_cast<std::size_t>(Threads * Each));
    // Each thread's own order is kept
    std::array<int, Threads> next{};
    for (const std::string &data : got)
    {
        const int value = std::stoi(data);
        EXPECT_EQ(value % 1000, next[static_cast<std::size_t>(value / 1000)]++);
    }
    EXPECT_EQ(log.Count("Plugin talker: from a thread"), static_cast<std::size_t>(Threads));
#endif
}

TEST_F(PluginHostFunctionTest, AClosedQueueRefusesSilentlyAndForgetsEverything)
{
    int calls = 0;
    PluginEvents::Subscribe(_plugin, "a", [&calls](std::string_view) { ++calls; });
    EXPECT_EQ(Post("a"), 0);
    PluginEvents::Close();
    const LogCapture log;
    EXPECT_NE(Post("a"), 0);
#ifndef N2ENGINE_PLATFORM_WEB
    std::atomic<int> fromThread{0};
    std::thread([&fromThread] { fromThread = Post("a"); }).join();
    EXPECT_NE(fromThread.load(), 0);
#endif
    EXPECT_TRUE(log.lines.empty());
    PluginEvents::Open();
    PluginEvents::Deliver();
    EXPECT_EQ(calls, 0);
    EXPECT_EQ(PluginEvents::SubscriberCount(), 0u);
}

#ifdef N2ENGINE_SCRIPTING_ENABLED
TEST_F(PluginHostFunctionTest, AScriptSubscribesAndUnsubscribes)
{
    EXPECT_EQ(RunLua(R"(
        got = ''
        local talker = Plugins.Get('talker')
        first = talker:On('closed', function(data) got = got .. '[' .. data .. ']' end)
        second = talker:On('closed', function(data) got = got .. #data; error('mine') end)
        if math.type(first) ~= 'integer' or first == second then return 'ids' end
        if pcall(talker.On, talker, 'a b', print) then return 'a bad name' end
        if pcall(talker.On, talker, 'a') then return 'no function' end
        return ''
    )"), "");
    const LogCapture log;
    Post("closed", "reward");
    PluginEvents::Deliver();
    EXPECT_EQ(RunLua("return got"), "[reward]6");
    EXPECT_EQ(log.Count("talker.closed callback error"), 1u) << "an error is logged and ends nothing";
    EXPECT_EQ(RunLua(R"(
        got = ''
        local talker = Plugins.Get('talker')
        if not talker:Off(first) or talker:Off(first) or talker:Off(-1) then return 'Off' end
        return ''
    )"), "");
    Post("closed");
    PluginEvents::Deliver();
    EXPECT_EQ(RunLua("return got"), "0");
    // A function the plugin registered under the name is the one a script gets
    EXPECT_EQ(RunLua("return tostring(Plugins.Get('ownoff').Off())"), "7");
    EXPECT_EQ(RunLua("return type(Plugins.Get('ownoff').On)"), "function");
}

TEST_F(PluginHostFunctionTest, ACallbackEndsWithItsScriptAndIsLetGo)
{
    const auto alive = std::make_shared<bool>(true);
    {
        const Scripting::ScriptLifetimeScope scope(alive);
        EXPECT_EQ(RunLua(R"(
            got = 0
            local talker = Plugins.Get('talker')
            talker:On('a', function() got = got + 1; talker:On('b', function() got = got + 10 end) end)
            return ''
        )"), "");
    }
    Post("a");
    PluginEvents::Deliver();
    EXPECT_EQ(PluginEvents::SubscriberCount(), 2u);
    Post("b");
    PluginEvents::Deliver();
    EXPECT_EQ(RunLua("return tostring(got)"), "11");
    *alive = false;
    Post("a");
    Post("b");
    PluginEvents::Deliver();
    EXPECT_EQ(RunLua("return tostring(got)"), "11") << "one made inside a callback belongs to the same script";
    EXPECT_EQ(PluginEvents::SubscriberCount(), 0u);
}

TEST_F(PluginHostFunctionTest, ACallbackOutlivesTheCoroutineItWasMadeIn)
{
    EXPECT_EQ(RunLua(R"(
        got = ''
        local talker = Plugins.Get('talker')
        coroutine.wrap(function() id = talker:On('closed', function(data) got = got .. data end) end)()
        waiting = coroutine.create(function()
            talker:On('closed', function(data) got = got .. '+' end)
            local kept = 'kept'
            coroutine.yield()
            return kept
        end)
        coroutine.resume(waiting)
        collectgarbage()
        collectgarbage()
        return ''
    )"), "");
    Post("closed", "a");
    PluginEvents::Deliver();
    EXPECT_EQ(RunLua(R"(
        if got ~= 'a+' then return got end
        local _, kept = coroutine.resume(waiting)
        if kept ~= 'kept' then return 'the waiting coroutine' end
        return Plugins.Get('talker'):Off(id) and '' or 'Off'
    )"), "");
}
#endif

// ----- the frame -----

TEST_F(PluginHostFunctionTest, AFrameDeliversOnceTheSceneHasAttachedEvenWithTheClockStopped)
{
    g_readyCalls = 0;
    Config::ApplicationOptions options;
    options.renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
    options.isHeadless = true;
    Window &window = Application::GetInstance().GetWindow();
    ASSERT_TRUE(window.InitWindow(options)) << window.GetInitError();
    Application::GetInstance().Set3DPhysicsBackend(nullptr);
    static int counter = 0;
    SceneManager::AddScene(Scene::Create("PluginHostFunctionTest_" + std::to_string(++counter)), true);
    SceneManager::ProcessAnyPendingSceneChange();
    const auto object = GameObject::Create("Listener");
    SceneManager::GetCurSceneRef().AddRootGameObject(object);
    object->AddComponent<Listener>();
    EXPECT_FALSE(SceneManager::GetCurSceneRef().HasProcessedAttachQueue());

    TickOptions still;
    still.render = false;
    still.deltaSeconds = 0.0; // the game's clock stands
    Post("ready"); // while the scene is new: it waits for the script that will listen
    Application::GetInstance().Tick(still);
    EXPECT_EQ(g_readyCalls, 0);
    Application::GetInstance().Tick(still);
    EXPECT_EQ(g_readyCalls, 1);
    Application::GetInstance().Tick(still);
    EXPECT_EQ(g_readyCalls, 1);

    SceneManager::AddScene(Scene::Create("PluginHostFunctionTest_Empty_" + std::to_string(++counter)), true);
    SceneManager::ProcessAnyPendingSceneChange();
    window.Shutdown();
}

// ----- the profiler -----

TEST_F(PluginHostFunctionTest, APluginRecordsScopesAndCounters)
{
    namespace P = N2Engine::Profiling;
    EXPECT_EQ((g_host->engine_features & N2_FEATURE_PROFILER) != 0, P::kRecorderBuilt);
    const std::uint32_t name = g_host->profile_name(g_host->context, "Find path");
    EXPECT_EQ(g_host->profile_name(g_host->context, nullptr), 0u);
    g_host->profile_end(g_host->context); // one too many is nothing
    if (!P::kRecorderBuilt)
    {
        EXPECT_EQ(name, 0u);
        return;
    }
    P::StartOptions options;
    options.mainEvents = options.threadEvents = 1 << 14;
    ASSERT_TRUE(P::Start(options));
    for (int i = 0; i < 100; ++i)
    {
        g_host->profile_begin(g_host->context, name);
    }
    for (int i = 0; i < 100; ++i)
    {
        g_host->profile_end(g_host->context);
    }
    g_host->profile_counter(g_host->context, name, 3.0);
    P::Stop();
    const P::Recording recording = P::Take();
    ASSERT_EQ(recording.lanes.front().events.size(), 64u * 2 + 1) << "the deepest ones are not recorded, and none is left open";
    EXPECT_EQ(recording.names[name].name, "talker: Find path");
    EXPECT_EQ(recording.names[name].category, P::Category::Plugin);
}

// ----- the platform -----

TEST_F(PluginHostFunctionTest, ThePlatformIsNotAvailableUntilAPlayerSetsIt)
{
    PluginRegistry &registry = PluginRegistry::Instance();
    registry.SetPlatform(std::nullopt);
    n2_platform platform{};
    platform.struct_size = sizeof(platform);
    EXPECT_NE(g_host->get_platform(g_host->context, &platform), 0);

    int activity = 0;
    n2_platform known{};
    known.struct_size = sizeof(known);
    known.kind = N2_PLATFORM_ANDROID;
    known.activity = &activity;
    registry.SetPlatform(known);
    EXPECT_EQ(g_host->get_platform(g_host->context, &platform), 0);
    EXPECT_EQ(platform.kind, N2_PLATFORM_ANDROID);
    EXPECT_EQ(platform.activity, &activity);
    EXPECT_EQ(platform.window, nullptr);
    EXPECT_EQ(platform.struct_size, sizeof(platform));

    // A struct that is too small for the first version, and one of a later version: only what the host knows is written
    platform.struct_size = 8;
    EXPECT_NE(g_host->get_platform(g_host->context, &platform), 0);
    EXPECT_NE(g_host->get_platform(g_host->context, nullptr), 0);
    struct
    {
        n2_platform platform;
        std::uint64_t later;
    } newer{};
    newer.later = 5;
    newer.platform.struct_size = sizeof(newer);
    EXPECT_EQ(g_host->get_platform(g_host->context, &newer.platform), 0);
    EXPECT_EQ(newer.platform.struct_size, sizeof(newer));
    EXPECT_EQ(newer.later, 5u);
    registry.SetPlatform(std::nullopt);
}

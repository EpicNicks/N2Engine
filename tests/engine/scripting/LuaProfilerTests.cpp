#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <math/UUID.hpp>
#include <profiler/Profiler.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;
namespace fs = std::filesystem;
namespace P = N2Engine::Profiling;

// What the profiler records of scripts: their callbacks by file, their coroutines, the scopes they open themselves with
// Lua's Profiler table, and that they cannot tell whether they are recorded (issue #644, docs/profiler.html)
class LuaProfilerTest : public ::testing::Test
{
protected:
    static inline fs::path s_root;
    GameObject::Ptr _go;
    LuaComponent *_component = nullptr;

    static sol::state &Lua() { return LuaRuntime::Instance().GetState(); }

    static void SetUpTestSuite()
    {
        ASSERT_TRUE(LuaRuntime::Instance().Initialize());
        s_root = fs::temp_directory_path() / "n2engine_lua_profiler_tests";
        std::error_code ec;
        fs::remove_all(s_root, ec);
        fs::create_directories(s_root / "assets" / "prof");
        std::ofstream(s_root / "assets" / "prof" / "Probe.lua") << R"(
            local Probe = {}
            Probe.__index = Probe
            function Probe:OnUpdate()
                if prof_body then prof_body(self) end
            end
            return Probe
        )";
        IO::ResourceUUID::Initialize(Math::UUID::Random());
        IO::ResourceLoader::Instance().Initialize(s_root);
    }

    static void TearDownTestSuite()
    {
        std::error_code ec;
        fs::remove_all(s_root, ec);
    }

    void SetUp() override
    {
        SceneManager::AddScene(Scene::Create(std::string("LuaProfiler_") +
                                             ::testing::UnitTest::GetInstance()->current_test_info()->name()), true);
        SceneManager::ProcessAnyPendingSceneChange();
        _go = GameObject::Create("Runner");
        SceneManager::GetCurScene()->AddRootGameObject(_go);
        _component = _go->AddComponent<LuaComponent>();
        _component->SetScript(IO::ResourcePath("res://prof/Probe.lua"));
        ASSERT_FALSE(_component->HasMissingScript());
    }

    void TearDown() override
    {
        P::Stop();
        (void)P::Take();
        Lua()["prof_body"] = sol::lua_nil;
        Lua()["prof_out"] = sol::lua_nil;
    }

    static void Define(const std::string &body) { Lua().safe_script("prof_body = " + body); }

    /// One OnUpdate, recorded: the events' names, "B:" and "E:", of the script and user categories
    std::string Record()
    {
        P::StartOptions options;
        options.mainEvents = options.threadEvents = 1 << 14;
        EXPECT_TRUE(P::Start(options));
        _component->OnUpdate();
        P::Stop();
        _recording = P::Take();
        std::string text;
        for (const P::RawEvent &event : _recording.lanes.front().events)
        {
            const auto kind = static_cast<P::EventKind>(event.kindAndName >> P::kKindShift);
            const P::NameInfo &name = _recording.names[event.kindAndName & P::kNameMask];
            if (name.category != P::Category::Script && name.category != P::Category::User)
            {
                continue;
            }
            const char *const mark = kind == P::EventKind::Begin ? "B:" : kind == P::EventKind::End ? "E:" : "C:";
            text += (text.empty() ? "" : " ") + (mark + name.name);
        }
        return text;
    }
    P::Recording _recording;
};

#define N2_NEEDS_RECORDER()                                                                                              \
    if (!P::kRecorderBuilt)                                                                                              \
    GTEST_SKIP() << "built with N2ENGINE_USE_PROFILER=OFF"

TEST_F(LuaProfilerTest, ACallbackIsNamedByItsFileAndRunsForItsObject)
{
    N2_NEEDS_RECORDER();
    Define("function() local t = {} for i = 1, 100 do t[i] = { i } end end");
    EXPECT_EQ(Record(), "B:OnUpdate E:OnUpdate");
    const auto info = std::ranges::find(_recording.names, std::string("res://prof/Probe.lua"), &P::NameInfo::source);
    ASSERT_NE(info, _recording.names.end());
    EXPECT_EQ(info->category, P::Category::Script);
    bool object = false;
    for (const P::RawEvent &event : _recording.lanes.front().events)
    {
        const auto kind = static_cast<P::EventKind>(event.kindAndName >> P::kKindShift);
        if ((event.kindAndName & P::kNameMask) != static_cast<P::NameId>(info - _recording.names.begin()))
        {
            continue;
        }
        if (kind == P::EventKind::Begin)
        {
            ASSERT_LT(event.argument, _recording.objects.size());
            object = _recording.objects[event.argument].name == "Runner" &&
                     _recording.objects[event.argument].id == _go->GetUUID().ToString();
        }
        else if (kind == P::EventKind::End)
        {
            EXPECT_GT(event.argument, 4000u) << "the tables it made";
        }
    }
    EXPECT_TRUE(object);
}

TEST_F(LuaProfilerTest, ScriptsOpenScopesOfTheirOwn)
{
    N2_NEEDS_RECORDER();
    Define(R"(function()
        Profiler.Begin('a')
        prof_out = { Profiler.Measure('m', function(x, y) return x + y, nil, 'z' end, 2, 3) }
        Profiler.End()
        Profiler.Counter('enemies', 12)
    end)");
    EXPECT_EQ(Record(), "B:OnUpdate B:a B:m E:m E:a C:enemies E:OnUpdate");
    const sol::table out = Lua()["prof_out"];
    EXPECT_EQ(out.get<int>(1), 5);
    EXPECT_EQ(out.get<std::string>(3), "z") << "every result, also after a nil";
}

TEST_F(LuaProfilerTest, AnOpenScopeEndsWithItsCallback)
{
    N2_NEEDS_RECORDER();
    Define("function() Profiler.Begin('left') Profiler.Begin('inside') end");
    EXPECT_EQ(Record(), "B:OnUpdate B:left B:inside E:inside E:left E:OnUpdate");
    Define("function() Profiler.End() Profiler.Begin('b') Profiler.End() end");
    EXPECT_EQ(Record(), "B:OnUpdate B:b E:b E:OnUpdate") << "an End too many ends nothing of the engine's";
}

TEST_F(LuaProfilerTest, MeasureEndsItsScopeWhenItsFunctionFails)
{
    N2_NEEDS_RECORDER();
    Define(R"(function()
        prof_out = { pcall(Profiler.Measure, 'm', function() Profiler.Begin('x') error('no') end) }
        Profiler.Begin('after')
        Profiler.End()
    end)");
    EXPECT_EQ(Record(), "B:OnUpdate B:m B:x E:x E:m B:after E:after E:OnUpdate");
    EXPECT_FALSE(Lua()["prof_out"][1].get<bool>());
}

TEST_F(LuaProfilerTest, MeasureLetsItsFunctionYield)
{
    N2_NEEDS_RECORDER();
    Define(R"(function()
        local co = coroutine.wrap(function()
            return Profiler.Measure('m', function() coroutine.yield(1) return 2 end)
        end)
        prof_out = { co(), co() }
    end)");
    (void)Record();
    const sol::table out = Lua()["prof_out"];
    EXPECT_EQ(out.get<int>(1), 1);
    EXPECT_EQ(out.get<int>(2), 2);
}

TEST_F(LuaProfilerTest, WorksTheSameWhileNothingIsRecorded)
{
    Define(R"(function()
        Profiler.Begin('a')
        prof_out = { Profiler.Measure('m', function(...) return select('#', ...), ... end, nil, 7) }
        Profiler.End()
        Profiler.End()
        Profiler.Counter('c', 1)
    end)");
    _component->OnUpdate();
    const sol::table out = Lua()["prof_out"];
    EXPECT_EQ(out.get<int>(1), 2);
    EXPECT_EQ(out.get<int>(3), 7);
    // Nothing tells a script that it is watched, or how long anything took
    const sol::table profiler = Lua()["Profiler"];
    std::vector<std::string> functions;
    for (const auto &[key, value] : profiler)
    {
        functions.push_back(key.as<std::string>());
    }
    std::ranges::sort(functions);
    EXPECT_EQ(functions, (std::vector<std::string>{"Begin", "Counter", "End", "Measure"}));
    EXPECT_FALSE(Lua().safe_script("return pcall(Profiler.Begin, 5)", sol::script_pass_on_error).get<bool>());
}

TEST_F(LuaProfilerTest, ACoroutineIsNamedByTheFunctionItRuns)
{
    N2_NEEDS_RECORDER();
    Define("function(self) self.component:StartCoroutine(function() coroutine.yield() end) end");
    _component->OnUpdate();
    Define("function() end");
    P::StartOptions options;
    options.mainEvents = options.threadEvents = 1 << 14;
    ASSERT_TRUE(P::Start(options));
    SceneManager::GetCurScene()->AdvanceCoroutines();
    SceneManager::GetCurScene()->AdvanceCoroutines();
    P::Stop();
    _recording = P::Take();
    EXPECT_TRUE(std::ranges::any_of(_recording.names, [](const P::NameInfo &name)
                                    { return name.category == P::Category::Script && name.name == "coroutine"; }));
}

// The level "functions": the hook that counts the instruction budget also notes which function runs
TEST_F(LuaProfilerTest, SamplesNameTheFunctionThatRuns)
{
    N2_NEEDS_RECORDER();
    Lua().safe_script(R"(
local function busy(n)
    local x = 0
    for i = 1, n do x = x + i % 7 end
    return x
end
prof_body = function() busy(20000) end
)", "res://prof/Busy.lua");
    const auto samples = [this](const P::Level level)
    {
        P::StartOptions options;
        options.level = level;
        options.mainEvents = options.threadEvents = 1 << 14;
        EXPECT_TRUE(P::Start(options));
        _component->OnUpdate();
        P::Stop();
        _recording = P::Take();
        std::vector<P::RawEvent> found;
        for (const P::RawEvent &event : _recording.lanes.front().events)
        {
            if (static_cast<P::EventKind>(event.kindAndName >> P::kKindShift) == P::EventKind::Sample)
            {
                found.push_back(event);
            }
        }
        return found;
    };
    const LuaLimits before = LuaRuntime::Instance().GetLimits();
    for (const std::uint64_t budget : {before.instructionsPerEntry, std::uint64_t{0}}) // 0: no budget, so no hook of its own
    {
        LuaLimits limits = before;
        limits.instructionsPerEntry = budget;
        LuaRuntime::Instance().SetLimits(limits);
        const std::vector<P::RawEvent> found = samples(P::Level::Functions);
        EXPECT_GT(found.size(), 20u) << "one every 1000 instructions, and the loop runs over 60000";
        for (const P::RawEvent &event : found)
        {
            const P::NameInfo &name = _recording.names[event.kindAndName & P::kNameMask];
            EXPECT_EQ(name.name, "busy");
            EXPECT_EQ(name.source, "res://prof/Busy.lua:2");
            EXPECT_EQ(event.argument, 4u) << "the loop's line";
        }
        EXPECT_TRUE(samples(P::Level::Detailed).empty());
    }
    LuaRuntime::Instance().SetLimits(before);
}

TEST_F(LuaProfilerTest, SamplingDoesNotChangeWhatABudgetAllows)
{
    N2_NEEDS_RECORDER();
    const LuaLimits before = LuaRuntime::Instance().GetLimits();
    LuaLimits limits = before;
    limits.instructionsPerEntry = 50'000;
    LuaRuntime::Instance().SetLimits(limits);
    // Through a coroutine too: what it ran is charged to its caller's budget
    Define(R"(function()
        prof_out = 0
        local work = coroutine.wrap(function() while true do for i = 1, 300 do prof_out = prof_out + 1 end coroutine.yield() end end)
        while true do prof_out = prof_out + 1 work() end
    end)");
    const auto count = [this](const bool sampled)
    {
        if (sampled)
        {
            P::StartOptions options;
            options.level = P::Level::Functions;
            options.mainEvents = options.threadEvents = 1 << 14;
            EXPECT_TRUE(P::Start(options));
        }
        _component->OnUpdate();
        P::Stop();
        (void)P::Take();
        return Lua()["prof_out"].get<int>();
    };
    const int plain = count(false);
    EXPECT_GT(plain, 1000);
    EXPECT_EQ(count(true), plain);
    EXPECT_EQ(count(false), plain);
    LuaRuntime::Instance().SetLimits(before);
}

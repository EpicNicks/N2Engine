// Issue #604: how the engine finds and calls a script's callback (LuaComponent::CallLuaMethod), and what one costs
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;

namespace
{
    class LuaCallbackTest : public ::testing::Test
    {
    protected:
        std::filesystem::path root;

        void SetUp() override
        {
            root = std::filesystem::temp_directory_path() / "n2engine_lua_callback_tests";
            std::filesystem::remove_all(root);
            std::filesystem::create_directories(root / "assets");
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
            IO::ResourceUUID::Initialize(Math::UUID::Random());
            LuaRuntime::Instance().GetState()["Calls"] = 0;
        }

        void TearDown() override
        {
            LuaRuntime::Instance().GetState()["Calls"] = sol::lua_nil;
            LuaRuntime::Instance().GetState()["Asked"] = sol::lua_nil;
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }

        /// Components of one script, each on an object of its own
        std::vector<GameObject::Ptr> Make(const std::string &name, const std::string &source, const int count = 1)
        {
            std::ofstream(root / "assets" / (name + ".lua"), std::ios::binary) << source;
            IO::ResourceLoader::Instance().Initialize(root);
            std::vector<GameObject::Ptr> objects;
            for (int i = 0; i < count; ++i)
            {
                objects.push_back(GameObject::Create("Scripted"));
                objects.back()->AddComponent<LuaComponent>()->SetScript(IO::ResourcePath("res://" + name + ".lua"));
            }
            return objects;
        }

        static LuaComponent &Script(const GameObject::Ptr &object) { return *object->GetComponent<LuaComponent>(); }
        static int Calls() { return LuaRuntime::Instance().GetState()["Calls"]; }
    };
}

TEST_F(LuaCallbackTest, AMethodIsFoundInTheObjectItsClassAndTheClassesAbove)
{
    const auto objects = Make("derived", R"(
        local Top = {} Top.__index = Top
        function Top:OnUpdate() Calls = Calls + 1 end
        function Top:OnLateUpdate() Calls = Calls + 100 end
        local Class = setmetatable({}, Top) Class.__index = Class
        function Class:OnFixedUpdate() self.count = (self.count or 0) + 1 Calls = Calls + 10 * self.count end
        return Class)");
    LuaComponent &script = Script(objects[0]);
    script.OnUpdate();
    EXPECT_EQ(Calls(), 1);
    script.OnFixedUpdate();
    script.OnFixedUpdate();
    EXPECT_EQ(Calls(), 31) << "self is the object's own table";
    script.OnLateUpdate();
    EXPECT_EQ(Calls(), 131);
}

TEST_F(LuaCallbackTest, AMethodThatTheScriptReplacesIsCalledFromThenOn)
{
    const auto objects = Make("replacing", R"(
        local Class = {} Class.__index = Class
        function Class:OnUpdate()
            Calls = Calls + 1
            self.OnUpdate = function() Calls = Calls + 10 Class.OnUpdate = function() Calls = Calls + 100 end self.OnUpdate = nil end
        end
        return Class)");
    LuaComponent &script = Script(objects[0]);
    script.OnUpdate();
    script.OnUpdate();
    EXPECT_EQ(Calls(), 11) << "one of its own";
    script.OnUpdate();
    EXPECT_EQ(Calls(), 111) << "the class's, which was replaced";
}

TEST_F(LuaCallbackTest, AnIndexFunctionIsAskedForTheMethodEachTime)
{
    const auto objects = Make("asking", R"(
        local Class = {}
        Class.__index = function(self, key)
            if key == 'OnUpdate' then
                Asked = (Asked or 0) + 1
                return function() Calls = Calls + 1 end
            end
        end
        return Class)");
    LuaComponent &script = Script(objects[0]);
    const int before = LuaRuntime::Instance().GetState()["Asked"];
    script.OnUpdate();
    script.OnUpdate();
    EXPECT_EQ(Calls(), 2);
    EXPECT_EQ(LuaRuntime::Instance().GetState()["Asked"].get<int>(), before + 2);
}

TEST_F(LuaCallbackTest, AnErrorIsReportedWithItsPlaceAndTheNextCallRuns)
{
    std::vector<std::string> errors;
    const auto handler = Logger::logEvent += [&](const std::string_view &message, const Logger::LogLevel level) {
        if (level == Logger::LogLevel::Error)
        {
            errors.emplace_back(message);
        }
    };
    const std::string body = R"(function Class:OnUpdate() Calls = Calls + 1 error('told') end return Class)";
    const auto plain = Make("plain", "local Class = {} Class.__index = Class " + body);
    const auto asked = Make("asked", "local Class = {} Class.__index = function(_, key) return rawget(Class, key) end " + body);
    lua_State *L = LuaRuntime::Instance().GetState().lua_state();
    const int top = lua_gettop(L);
    for (const auto *objects : {&plain, &asked})
    {
        Script((*objects)[0]).OnUpdate();
        Script((*objects)[0]).OnUpdate();
    }
    Logger::logEvent -= handler;
    EXPECT_EQ(Calls(), 4);
    EXPECT_EQ(lua_gettop(L), top) << "nothing stays on the stack";
    ASSERT_EQ(errors.size(), 4u);
    for (const std::string &error : errors)
    {
        EXPECT_NE(error.find("told"), std::string::npos) << error;
        EXPECT_NE(error.find("OnUpdate"), std::string::npos) << error;
        EXPECT_NE(error.find("stack traceback"), std::string::npos) << error;
    }
}

TEST_F(LuaCallbackTest, TheBudgetEndsBothWaysOfFindingAMethodAtTheSameInstruction)
{
    const std::string body = " function Class:OnUpdate() while true do Calls = Calls + 1 end end return Class";
    int counted[2] = {};
    int at = 0;
    for (const std::string index : {"Class", "rawget"})
    {
        const auto objects = Make("spin_" + index, "local Class = {} Class.__index = " +
                                                       (index == "Class" ? index : std::string("function(_, key) return rawget(Class, key) end")) + body);
        LuaRuntime::Instance().GetState()["Calls"] = 0;
        Script(objects[0]).OnUpdate();
        counted[at++] = Calls();
    }
    EXPECT_GT(counted[0], 0);
    // The index function's own few instructions are the script's, and count
    EXPECT_GE(counted[0], counted[1]);
    EXPECT_LE(counted[0] - counted[1], 3);
}

// Prints one "[BENCH] kind=lua-callback" line a case, which scripts/physics-bench-summary.py makes a table of in the CI job
// summary. Nothing judges a time. It runs only when it is asked for by name, as the CI step does: every test shares one Lua
// state, whose registry keeps the room that 30,000 scripts took, and LuaRegistryReserveTest doubles that room again and again.
class LuaCallbackBenchTest : public LuaCallbackTest
{
};

TEST_F(LuaCallbackBenchTest, AnEmptyUpdate)
{
#ifndef NDEBUG
    GTEST_SKIP() << "timings are read from optimised builds only";
#endif
    if (GTEST_FLAG_GET(filter).find("LuaCallbackBenchTest") == std::string::npos)
    {
        GTEST_SKIP() << "runs only with --gtest_filter=LuaCallbackBenchTest.*";
    }
    for (const int count : {100, 1'000, 10'000})
    {
        const std::string method = " function Class:OnUpdate() end return Class";
        const auto plain = Make("plain" + std::to_string(count), "local Class = {} Class.__index = Class" + method, count);
        const auto asked = Make("asked" + std::to_string(count),
                                "local Class = {} Class.__index = function(_, key) return rawget(Class, key) end" + method, count);
        const auto without = Make("without" + std::to_string(count), "local Class = {} Class.__index = Class return Class", count);
        lua_State *L = LuaRuntime::Instance().GetState().lua_state();
        ASSERT_EQ(luaL_dostring(L, "return function(self) end"), LUA_OK);

        const auto run = [](const std::vector<GameObject::Ptr> &objects) {
            std::vector<LuaComponent *> scripts;
            for (const auto &object : objects)
            {
                scripts.push_back(&Script(object));
            }
            return [scripts] {
                for (LuaComponent *script : scripts)
                {
                    script->OnUpdate();
                }
            };
        };
        const std::vector<std::pair<const char *, std::function<void()>>> cases{
            {"callback", run(plain)},
            {"index-function", run(asked)},
            {"no-callback", run(without)},
            {"budget-only", [count] {
                 for (int i = 0; i < count; ++i)
                 {
                     const LuaBudgetScope budget;
                 }
             }},
            {"bare-pcall", [count, L] {
                 for (int i = 0; i < count; ++i)
                 {
                     lua_pushvalue(L, -1);
                     lua_pushnil(L);
                     lua_pcall(L, 1, 0, 0);
                 }
             }},
        };
        for (const auto &[name, work] : cases)
        {
            std::vector<double> times;
            for (int i = 0; i < 60; ++i)
            {
                const auto start = std::chrono::steady_clock::now();
                work();
                times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
            }
            std::ranges::sort(times);
            std::printf("[BENCH] kind=lua-callback case=%s scripts=%d median_us=%.1f each_ns=%.0f\n", name, count,
                        times[times.size() / 2], times[times.size() / 2] * 1000.0 / count);
        }
        lua_pop(L, 1);
        std::fflush(stdout);
    }
}

// Entity systems and the Entities table in Lua (issue #563, docs/entities.html#lua-systems): files of a project, loaded into
// the game's Lua state. What a system sees of a chunk is in LuaChunkViewTests.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <math/UUID.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/LuaScript.hpp"
#include "engine/scripting/LuaSystems.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;
using ECS::SystemStage;
namespace fs = std::filesystem;

namespace
{
    constexpr const char *kWarm = R"(
        return {
            writes = { "Heat" },
            reads = { "Position" },
            without = { "Frozen" },
            components = { Heat = { degrees = 20.0, ticks = { type = "int", default = 3 }, at = Vector3(1, 2, 3) }, Frozen = {} },
            update = function(chunk, dt)
                local degrees, ticks, x = chunk.Heat.degrees, chunk.Heat.ticks, chunk.Position.x
                for i = 1, chunk.count do
                    degrees[i] = degrees[i] + x[i] * dt
                    ticks[i] = ticks[i] + 1
                end
            end
        }
    )";

    class LuaSystemsTest : public ::testing::Test
    {
    protected:
        fs::path root;
        std::vector<std::string> errors;
        std::size_t handler = 0;
        int scenes = 0;

        void SetUp() override
        {
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
            root = fs::temp_directory_path() / "n2engine_lua_systems_tests";
            std::error_code ec;
            fs::remove_all(root, ec);
            fs::create_directories(root / "assets");
            handler = Logger::logEvent += [this](const std::string_view message, const Logger::LogLevel level)
            {
                if (level == Logger::LogLevel::Error)
                {
                    errors.emplace_back(message);
                }
            };
        }

        void TearDown() override
        {
            Logger::logEvent -= handler;
            SceneManager::AddScene(Scene::Create("LuaSystems_After"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            std::error_code ec;
            fs::remove_all(root, ec);
            // No project of a later test has these systems
            fs::create_directories(root / "assets");
            IO::ResourceLoader::Instance().Initialize(root);
            LuaSystems::Instance().Load();
            fs::remove_all(root, ec);
        }

        void Write(const std::string &name, const std::string &source) const
        {
            const fs::path path = root / "assets" / "entity-systems" / (name + ".lua");
            fs::create_directories(path.parent_path());
            std::ofstream(path) << source;
        }

        /// The files as the project, and a scene without entities as the current one
        Scene &Start()
        {
            IO::ResourceUUID::Initialize(Math::UUID::Random());
            IO::ResourceLoader::Instance().Initialize(root);
            SceneManager::AddScene(Scene::Create("LuaSystems_" + std::to_string(++scenes)), true);
            SceneManager::ProcessAnyPendingSceneChange();
            return SceneManager::GetCurSceneRef();
        }

        /// As the editor does for a script that was saved
        void Reload(const std::string &name, const std::string &source) const
        {
            Write(name, source);
            const IO::ResourcePath path(IO::PathType::Resource, "entity-systems/" + name + ".lua");
            const auto cached = IO::ResourceLoader::Instance().Load<LuaScript>(path);
            ASSERT_NE(cached, nullptr);
            cached->SetSourceCode(source);
            LuaRuntime::Instance().ReloadModule(path, cached.get());
        }

        /// The Lua error, or ""
        static std::string Run(const std::string &code)
        {
            const LuaBudgetScope budget;
            const sol::protected_function_result result =
                LuaRuntime::Instance().GetState().safe_script(code, sol::script_pass_on_error);
            if (result.valid())
            {
                return {};
            }
            const sol::error error = result;
            return error.what();
        }

        [[nodiscard]] bool Logged(const std::string_view text) const
        {
            return std::ranges::any_of(errors, [text](const std::string &e) { return e.find(text) != std::string::npos; });
        }
    };
}

TEST_F(LuaSystemsTest, ASystemOfTheProjectRunsOnItsEntities)
{
    Write("warm", kWarm);
    Scene &scene = Start();
    EXPECT_EQ(Run(R"(
        one = Entities.Create({ Position = { x = 4 }, Heat = true })
        cold = Entities.Create({ Position = { x = 4 }, Heat = { degrees = 1 }, Frozen = true })
        assert(Entities.Count() == 2 and Entities.Count('Heat', 'Frozen') == 1 and Entities.Count('Velocity') == 0)
        assert(Entities.Get(one, 'Heat').degrees == 20 and Entities.Get(one, 'Heat').ticks == 3)
        assert(Entities.Get(one, 'Heat').at.z == 3)
    )"), "");
    EXPECT_EQ(LuaSystems::Instance().Names(), std::vector<std::string>{"entity-systems.warm"});
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    scene.RunEntitySystems(SystemStage::Frame, 0.5f);
    EXPECT_EQ(Run(R"(
        assert(Entities.Get(one, 'Heat').degrees == 22 and Entities.Get(one, 'Heat').ticks == 4)
        assert(Entities.Get(cold, 'Heat').degrees == 1, 'without')
    )"), "");
    EXPECT_TRUE(errors.empty()) << errors.front();
}

TEST_F(LuaSystemsTest, ASystemMayUseItsChunkInACoroutine)
{
    Write("warm", R"(
        return {
            writes = { "Heat" },
            reads = { "Position" },
            components = { Heat = { degrees = 20.0 } },
            update = function(chunk, dt)
                local warm = coroutine.wrap(function()
                    local degrees = chunk.Heat.degrees
                    coroutine.yield()
                    local x = chunk.Position.x
                    for i = 1, chunk.count do
                        degrees[i] = degrees[i] + x[i] * dt
                    end
                end)
                warm()
                warm()
            end
        }
    )");
    Scene &scene = Start();
    EXPECT_EQ(Run("one = Entities.Create({ Position = { x = 4 }, Heat = true })"), "");
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    EXPECT_EQ(Run("assert(Entities.Get(one, 'Heat').degrees == 24)"), "");
    EXPECT_TRUE(errors.empty()) << errors.front();
}

TEST_F(LuaSystemsTest, TheEntitiesTable)
{
    Start();
    EXPECT_EQ(Run(R"(
        assert(Entities.Count() == 0 and Entities.IsAlive(0) == false and Entities.Destroy(5) == false)
        local many = Entities.CreateMany({ Position = Vector3(1, 2, 3), Velocity = { y = 5 } }, 40)
        assert(#many == 40 and math.type(many[1]) == 'integer' and Entities.Count('Velocity') == 40)
        local e = many[7]
        assert(Entities.Get(e, 'Position').y == 2 and Entities.Get(e, 'Velocity').y == 5)
        assert(Entities.Get(e, 'Tint') == nil)
        assert(Entities.Set(e, 'Tint', Color(1, 0, 0, 1)) and Entities.Get(e, 'Tint').g == 0)
        assert(Entities.Set(e, 'Lifetime', { seconds = 9 }) and Entities.Get(e, 'Lifetime').seconds == 9)
        assert(Entities.Remove(e, 'Tint') and not Entities.Remove(e, 'Tint'))
        assert(Entities.Destroy(e) and not Entities.IsAlive(e) and Entities.Get(e, 'Position') == nil)
        assert(not Entities.Set(e, 'Position'))
    )"), "");
    const auto fails = [](const std::string &code, const std::string &expected)
    {
        const std::string error = Run(code);
        EXPECT_NE(error.find(expected), std::string::npos) << code << "\n" << error;
    };
    fails("Entities.Create({ Nobody = true })", "Entities.Create: there is no entity component 'Nobody'");
    fails("Entities.Create(3)", "Entities.Create: expected a table");
    fails("Entities.CreateMany({ Position = true }, -1)", "Entities.CreateMany: the count");
    fails("Entities.Set(1, 'Position', 3)", "Entities.Set: Position cannot be that value");
    fails("Entities.Get(1, 'Nobody')", "Entities.Get: there is no entity component 'Nobody'");
}

TEST_F(LuaSystemsTest, AnEntityFollowsItsParent)
{
    Scene &scene = Start();
    EXPECT_EQ(Run(R"(
        ship = Entities.Create({ Position = { x = 5 }, Velocity = { x = 2 } })
        gun = Entities.Create({ Parent = { entity = ship, position = Vector3(0, 1, 0) } })
        local at = Entities.Get(gun, 'Position')
        assert(at.x == 5 and at.y == 1, 'placed at once')
        shell = Entities.Create({ Lifetime = true })
        assert(Entities.Set(shell, 'Parent', { entity = gun, position = { z = 3 } }))
        assert(Entities.Get(shell, 'Position').z == 3)
        local ok, why = pcall(Entities.Set, ship, 'Parent', { entity = shell })
        assert(not ok and why:find('ancestors', 1, true) and Entities.Get(ship, 'Parent') == nil, why)
    )"), "");
    errors.clear(); // a debug build of sol2 also prints what a script catches
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    EXPECT_TRUE(errors.empty()) << errors.front();
    EXPECT_EQ(Run(R"(
        assert(Entities.Get(shell, 'Position').x == 6 and Entities.Get(shell, 'Position').y == 1)
        Entities.Destroy(ship)
        local ok, why = pcall(Entities.Create, { Parent = { entity = ship } })
        assert(not ok and why:find('its parent is gone', 1, true), why)
    )"), "");
    errors.clear();
    scene.RunEntitySystems(SystemStage::Fixed, 0.01f);
    EXPECT_EQ(Run("assert(Entities.Count() == 0)"), "");
    EXPECT_TRUE(errors.empty()) << errors.front();
}

TEST_F(LuaSystemsTest, EntitiesAreFoundByWhatTheyHave)
{
    Start();
    EXPECT_EQ(Run(R"(
        assert(Entities.First('Tint') == nil and #Entities.All('Tint') == 0)
        local plain = Entities.Create({ Position = true })
        local first = Entities.Create({ Position = true, Tint = true })
        local second = Entities.Create({ Position = true, Tint = true, Scale = true })
        assert(Entities.First('Tint') == first and Entities.First('Tint', 'Scale') == second)
        local all = Entities.All('Tint', 'Position')
        assert(#all == 2 and all[1] == first and all[2] == second)
        assert(#Entities.All('Position') == 3)
        assert(not pcall(Entities.First) and not pcall(Entities.All, 3) and not pcall(Entities.First, 'Nobody'))
    )"), "");
}

TEST_F(LuaSystemsTest, AScriptAsksWhoIsWhere)
{
    Start();
    EXPECT_EQ(Run(R"(
        assert(#Entities.Near(Vector3(0, 0, 0), 100) == 0 and Entities.Nearest(Vector3(0, 0, 0), 100) == nil)
        assert(Entities.Raycast(Vector3(0, 0, 0), Vector3(1, 0, 0), 100) == nil)
        local far = Entities.Create({ Position = Vector3(8, 0, 0), Body = { radius = 2 }, Tint = true })
        local point = Entities.Create({ Position = Vector3(3, 0, 0) })
        local all = Entities.Near(Vector3(0, 0, 0), 6)
        assert(#all == 2 and all[1] == point and all[2] == far)
        assert(#Entities.Near(Vector3(0, 0, 0), 5.5) == 1 and #Entities.Near(Vector3(0, 0, 0), 6, 'Tint') == 1)
        local nearest, distance = Entities.Nearest(Vector3(0, 0, 0), 50, 'Tint')
        assert(nearest == far and distance == 6)
        local hit, away, where = Entities.Raycast(Vector3(0, 0, 0), Vector3(5, 0, 0), 100)
        assert(hit == far and away == 6 and where.x == 6)
        local wall = Entities.Create({ Position = Vector3(0, 0, 4), BodyShape = { halfExtents = Vector3(3, 1, 0.5) } })
        assert(Entities.Raycast(Vector3(2.5, 0, 0), Vector3(0, 0, 1), 100) == wall)
        assert(select(2, Entities.Nearest(Vector3(2.5, 0, 0), 100, 'BodyShape')) == 3.5)
        Entities.Set(wall, 'BodyShape', { kind = 1, radius = 1, height = 4 })
        assert(select(2, Entities.Raycast(Vector3(0, 0.5, 0), Vector3(0, 0, 1), 100)) == 3)
        assert(Entities.Raycast(Vector3(2.5, 0, 0), Vector3(0, 0, 1), 100) == nil)
        assert(not pcall(Entities.Near, Vector3(0, 0, 0), -1) and not pcall(Entities.Near, Vector3(0, 0, 0), 1, 'Nobody'))

        local walker = Entities.Create({ Position = Vector3(0, 0, 0), Steering = { speed = 2 }, Seek = { entity = far } })
        assert(Entities.Get(walker, 'Seek').entity == far and Entities.Get(walker, 'Steering').lookAhead == 1)
    )"), "");
}

TEST_F(LuaSystemsTest, ALookNamesAssets)
{
    Write("skins", R"(return { reads = { "Look" }, writes = { "Skin" }, parallel = false,
        components = { Skin = { of = { type = "asset", default = "Sphere" }, worn = 0 } },
        update = function(chunk)
            local worn = chunk.Skin.worn
            for i = 1, chunk.count do
                worn[i] = worn[i] + 1
                chunk:Set(chunk.entities[i], "Look", { mesh = "Quad" })
            end
            found, why = pcall(function() return chunk.Look.mesh end)
        end })");
    Write("threads", R"(return { reads = { "Look", "Skin" }, writes = { "Tint" }, parallel = true, order = 1,
        update = function(chunk)
            chunk:Set(chunk.entities[1], "Look", { mesh = "" })
            chunk:Set(chunk.entities[1], "Look", { mesh = "Cube" })
        end })");
    Scene &scene = Start();
    EXPECT_EQ(Run(R"(
        thing = Entities.Create({ Position = true, Look = { mesh = "Cube" }, Skin = true })
        local look = Entities.Get(thing, 'Look')
        assert(look.mesh == 'Cube' and look.material == '' and Entities.Get(thing, 'Skin').of == 'Sphere')
        local ok, why = pcall(Entities.Set, thing, 'Look', { mesh = 'res://nobody.obj' })
        assert(not ok and why:find('Look.mesh cannot be that value: it takes the path', 1, true), why)
        ok = pcall(Entities.Set, thing, 'Look', { mesh = 3 })
        assert(not ok and Entities.Get(thing, 'Look').mesh == 'Cube')
    )"), "");
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    EXPECT_EQ(Run(R"(
        assert(Entities.Get(thing, 'Look').mesh == 'Quad' and Entities.Get(thing, 'Skin').worn == 1)
        assert(not found and why:find('Look.mesh is an asset', 1, true), why)
    )"), "");
    EXPECT_FALSE(Logged("entity-systems.skins"));
    Run("Entities.Set(thing, 'Tint')");
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    EXPECT_TRUE(Logged("Look.mesh cannot be that value")) << "no path on a thread of its own, and \"\" was fine";
}

TEST_F(LuaSystemsTest, AWrongFileIsLeftOutWithItsReason)
{
    const std::vector<std::pair<std::string, std::string>> wrong{
        {"return { reads = { 'Position' } }", "'update' must be a function"},
        {"return { update = function() end }", "names no component"},
        {"return { reads = { 'Position' }, upate = function() end }", "unknown key 'upate'"},
        {"return { reads = { 'Position' }, stage = 'late', update = function() end }", "'stage' must be"},
        {"return { reads = { 'Position' }, order = 1.5, update = function() end }", "'order' must be"},
        {"return { reads = { 'Position' }, writes = { 'Position' }, update = function() end }", "names 'Position' twice"},
        {"return { reads = { 'Nobody' }, update = function() end }", "no entity component 'Nobody'"},
        {"return { reads = 'Position', update = function() end }", "'reads' must be a list"},
        {"return { reads = { 'Position' }, components = { Tint = { a = 1 } }, update = function() end }", "'Tint' must be"},
        {"return { reads = { 'A' }, components = { A = { a = 'x' } }, update = function() end }", "components.A.a"},
        {"return { reads = { 'A' }, components = { A = { a = { type = 'int', default = {} } } }, update = function() end }",
         "its default does not fit"},
        {"return { reads = ", "Failed to load module"},
    };
    for (std::size_t i = 0; i < wrong.size(); ++i)
    {
        Write("wrong" + std::to_string(i), wrong[i].first);
    }
    Write("good", "return { reads = { 'Position' }, stage = 'frame', order = -2, "
                  "update = function(chunk) good_ran = chunk.count end }");
    Scene &scene = Start();
    EXPECT_EQ(Run("Entities.Create({ Position = true })"), "");
    for (const auto &[source, reason] : wrong)
    {
        EXPECT_TRUE(Logged(reason)) << source;
    }
    scene.RunEntitySystems(SystemStage::Frame, 0.1f);
    EXPECT_EQ(Run("assert(good_ran == 1)"), "");
}

TEST_F(LuaSystemsTest, TwoFilesMayDescribeTheSameComponentButNotDifferently)
{
    const auto source = [](const std::string &fields)
    { return "return { reads = { 'Shared' }, components = { Shared = " + fields + " }, update = function() end }"; };
    Write("a", source("{ x = 1.0, y = 2.0 }"));
    Write("b", source("{ y = 2.0, x = 1.0 }"));
    Write("c", source("{ x = 1.0 }"));
    Start().GetOrCreateEntities();
    EXPECT_EQ(LuaSystems::Instance().Names(), (std::vector<std::string>{"entity-systems.a", "entity-systems.b"}));
    EXPECT_TRUE(Logged("entity-systems.a describes the component 'Shared' otherwise"));
}

TEST_F(LuaSystemsTest, AnErrorInUpdateIsSaidOnceAndTheOtherSystemsGoOn)
{
    Write("a_bad", "return { writes = { 'Position' }, update = function(chunk) chunk.Position.x[1] = 7 error('oops') end }");
    Write("b_good", "return { reads = { 'Position' }, update = function(chunk) good_runs = (good_runs or 0) + 1 end }");
    Scene &scene = Start();
    EXPECT_EQ(Run("good_runs = nil one = Entities.Create({ Position = true })"), "");
    for (int i = 0; i < 3; ++i)
    {
        scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    }
    EXPECT_EQ(Run("assert(good_runs == 3 and Entities.Get(one, 'Position').x == 0)"), "");
    EXPECT_EQ(std::ranges::count_if(errors, [](const std::string &e) { return e.find("oops") != std::string::npos; }), 1);
}

TEST_F(LuaSystemsTest, OneThatNeverEndsIsStopped)
{
    Write("endless", "return { reads = { 'Position' }, update = function() endless_runs = (endless_runs or 0) + 1 "
                     "while true do end end }");
    Scene &scene = Start();
    EXPECT_EQ(Run("endless_runs = nil Entities.Create({ Position = true })"), "");
    const LuaLimits before = LuaRuntime::Instance().GetLimits();
    LuaRuntime::Instance().SetLimits({200'000, before.maxBytes});
    for (int i = 0; i < 3; ++i)
    {
        scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    }
    LuaRuntime::Instance().SetLimits(before);
    EXPECT_EQ(Run("assert(endless_runs == 1)"), "");
    EXPECT_TRUE(Logged("it is stopped until"));
}

TEST_F(LuaSystemsTest, AParallelSystemRunsWithoutTheEngine)
{
    Write("grow", "return { parallel = true, writes = { 'Size' }, components = { Size = { value = 1.0 } }, "
                  "update = function(chunk, dt) local v = chunk.Size.value "
                  "for i = 1, chunk.count do v[i] = v[i] + dt * i / i end end }");
    // The game's state has the engine, so this one loads there; a thread's state does not
    Write("wrong", "local up = Vector3(0, 1, 0) return { parallel = true, reads = { 'Position' }, update = function() end }");
    Write("maybe", "return { parallel = 1, reads = { 'Position' }, update = function() end }");
    Scene &scene = Start();
    EXPECT_EQ(Run("many = Entities.CreateMany({ Size = true }, 5000)"), "");
    EXPECT_TRUE(Logged("entity-systems.wrong is left out: "));
    EXPECT_TRUE(Logged("a parallel system has no 'Vector3'"));
    EXPECT_TRUE(Logged("'parallel' must be true or false"));
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    EXPECT_EQ(Run("for _, e in ipairs(many) do assert(Entities.Get(e, 'Size').value == 2) end"), "");

    Reload("grow", "return { parallel = true, writes = { 'Size' }, components = { Size = { value = 1.0 } }, "
                   "update = function(chunk) chunk.Size.value[1] = 100 end }");
    scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
    EXPECT_EQ(Run("assert(Entities.Get(many[1], 'Size').value == 100 and Entities.Get(many[2], 'Size').value == 2)"), "");
}

TEST_F(LuaSystemsTest, AHotReloadReplacesTheSystem)
{
    const auto adds = [](const std::string &amount)
    {
        return "return { writes = { 'Count' }, components = { Count = { n = " + amount + " } }, update = function(chunk) "
               "local n = chunk.Count.n for i = 1, chunk.count do n[i] = n[i] + " + amount + " end end }";
    };
    Write("adds", adds("1.0"));
    Scene &scene = Start();
    EXPECT_EQ(Run("one = Entities.Create({ Count = true })"), "");
    scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    EXPECT_EQ(Run("assert(Entities.Get(one, 'Count').n == 2)"), "");

    // Other defaults, the same fields: the entities there are still have the component
    Reload("adds", adds("10.0"));
    scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    EXPECT_EQ(Run("assert(Entities.Get(one, 'Count').n == 12)"), "");
    EXPECT_EQ(Run("assert(Entities.Get(Entities.Create({ Count = true }), 'Count').n == 10)"), "");

    // A slip while editing: the last one that worked goes on
    Reload("adds", "return { writes = ");
    Reload("adds", "return { writes = { 'Count' } }");
    scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    EXPECT_EQ(Run("assert(Entities.Get(one, 'Count').n == 22)"), "");

    // Other fields: another component of the same name, which the old entities do not have
    Reload("adds", "return { writes = { 'Count' }, components = { Count = { n = 0.0, m = 1.0 } }, "
                   "update = function(chunk) chunk.Count.m[1] = 5 end }");
    scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    EXPECT_EQ(Run(R"(
        assert(Entities.Get(one, 'Count') == nil and Entities.IsAlive(one))
        two = Entities.Create({ Count = true })
    )"), "");
    scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    EXPECT_EQ(Run("assert(Entities.Get(two, 'Count').m == 5)"), "");
}

TEST_F(LuaSystemsTest, TheNextSceneReadsTheFilesThatChanged)
{
    Write("one", "return { reads = { 'Position' }, update = function() which = 'old' end }");
    Start().GetOrCreateEntities();
    Write("one", "return { reads = { 'Position' }, update = function() which = 'new' end }");
    Write("two", "return { reads = { 'Position' }, update = function() two_ran = true end }");
    Scene &scene = Start();
    EXPECT_EQ(Run("Entities.Create({ Position = true })"), "");
    scene.RunEntitySystems(SystemStage::Fixed, 0.1f);
    EXPECT_EQ(Run("assert(which == 'new' and two_ran)"), "");

    std::error_code ec;
    fs::remove(root / "assets" / "entity-systems" / "two.lua", ec);
    Start().GetOrCreateEntities();
    EXPECT_EQ(LuaSystems::Instance().Names(), std::vector<std::string>{"entity-systems.one"});
}

TEST_F(LuaSystemsTest, ACrowdCanHaveTheirComponents)
{
    Write("warm", kWarm);
    Scene &scene = Start();
    const auto object = GameObject::Create("Crowd");
    auto *crowd = object->AddComponent<Rendering::Crowd>();
    crowd->SetStartCount(5);
    crowd->SetComponents("Heat");
    scene.AddRootGameObject(object);
    scene.ProcessAttachQueue();
    crowd->Spawn(5);
    EXPECT_EQ(Run("assert(Entities.Count('Heat') >= 5)"), "");
    EXPECT_TRUE(errors.empty()) << errors.front();
}

// Beside the C++ numbers of EntitiesBenchTests: the same movement, written in Lua
class LuaEntitiesBenchTest : public LuaSystemsTest
{
};

TEST_F(LuaEntitiesBenchTest, AMovementSystem)
{
#ifndef NDEBUG
    GTEST_SKIP() << "timings are read from optimised builds only";
#endif
    const std::string body = R"(
        writes = { 'Position' }, reads = { 'Velocity' }, update = function(chunk, dt)
            local x, y, z = chunk.Position.x, chunk.Position.y, chunk.Position.z
            local vx, vy, vz = chunk.Velocity.x, chunk.Velocity.y, chunk.Velocity.z
            for i = 1, chunk.count do
                x[i] = x[i] + vx[i] * dt
                y[i] = y[i] + vy[i] * dt
                z[i] = z[i] + vz[i] * dt
            end
        end }
    )";
    const std::vector<std::pair<int, bool>> cases{{10'000, false}, {10'000, true}, {100'000, false}, {100'000, true}};
    for (const auto &[count, parallel] : cases)
    {
        Write("move", std::string("return { parallel = ") + (parallel ? "true," : "false,") + body);
        Scene &scene = Start();
        ECS::Entities &store = scene.GetOrCreateEntities();
        ASSERT_TRUE(store.RemoveSystem("MoveSystem"));
        std::vector<ECS::Entity> all;
        store.Create(ECS::EntityTemplate().With<ECS::Position>().With<ECS::Velocity>({1, 2, 3}),
                     static_cast<std::size_t>(count), &all);
        std::vector<double> times;
        for (int i = 0; i < 20; ++i)
        {
            const auto start = std::chrono::steady_clock::now();
            scene.RunEntitySystems(SystemStage::Fixed, 0.5f);
            times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
        }
        EXPECT_EQ(store.Get<ECS::Position>(all.back())->z, 30.0f);
        std::ranges::sort(times);
        std::printf("[BENCH] kind=entities case=lua entities=%d workers=%u median_us=%.0f worst_us=%.0f\n", count,
                    parallel ? Jobs::WorkerPool::Shared().WorkerCount() : 0u, times[times.size() / 2], times.back());
        std::fflush(stdout);
    }
}

TEST_F(LuaSystemsTest, AnEditorReadsTheSameComponentsWithoutRunningTheFiles)
{
    Write("warm", kWarm);
    Write("bad", R"(return { components = { Position = { x = 1 }, Turned = { by = Quaternion.Identity() } } })");
    Write("worse", "this is no Lua");
    Start();
    std::vector<std::string> problems;
    const std::vector<ECS::ComponentDesc> described = LuaSystems::DescribedComponents(problems);
    EXPECT_TRUE(LuaSystems::Instance().Names().empty()) << "nothing was loaded for it";
    ASSERT_EQ(described.size(), 2u);
    EXPECT_EQ(described[0].name, "Frozen");
    EXPECT_EQ(described[1].name, "Heat");
    EXPECT_EQ(problems.size(), 3u) << "the engine's name, the type that cannot be told, and the file that does not compile";
    for (const std::string &problem : problems)
    {
        EXPECT_TRUE(problem.starts_with("res://entity-systems/")) << problem;
    }

    // The game reads the file itself: it must come to the same
    LuaSystems::Instance().Load();
    const ECS::ComponentId heat = ECS::ComponentTypes::Find("Heat");
    ASSERT_TRUE(heat.IsValid());
    const ECS::ComponentDesc &real = ECS::ComponentTypes::Get(heat);
    EXPECT_EQ(described[1].size, real.size);
    EXPECT_EQ(described[1].defaults, real.defaults);
    ASSERT_EQ(described[1].fields.size(), real.fields.size());
    for (std::size_t i = 0; i < real.fields.size(); ++i)
    {
        EXPECT_EQ(described[1].fields[i].name, real.fields[i].name);
        EXPECT_EQ(described[1].fields[i].kind, real.fields[i].kind);
        EXPECT_EQ(described[1].fields[i].offset, real.fields[i].offset);
    }
    EXPECT_FALSE(errors.empty()) << "the game says what is wrong with the two others";
}

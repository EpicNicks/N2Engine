// What a Lua entity system sees of a chunk (issue #563, docs/entities.html#lua-systems), in a Lua state of its own.

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include <math/Vector3.hpp>
#include <sol/sol.hpp>

#include "scripting/LuaChunkView.hpp"
#include "scripting/LuaEntityValues.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"

using namespace N2Engine;
using namespace N2Engine::ECS;
using namespace N2Engine::Scripting;

namespace
{
    struct Mood
    {
        float anger;
        std::int32_t steps;
        Entity friendly;
        Math::Vector3 home{};
        bool awake;
    };

    ComponentId MoodType()
    {
        ComponentDesc desc;
        desc.name = "luaview.Mood";
        desc.size = sizeof(Mood);
        desc.alignment = alignof(Mood);
        desc.fields = {{"anger", FieldKind::Float, offsetof(Mood, anger)},
                       {"steps", FieldKind::Int, offsetof(Mood, steps)},
                       {"friendly", FieldKind::Entity, offsetof(Mood, friendly)},
                       {"home", FieldKind::Vector3, offsetof(Mood, home)},
                       {"awake", FieldKind::Bool, offsetof(Mood, awake)}};
        return ComponentTypes::Register(desc);
    }

    class LuaChunkViewTest : public ::testing::Test
    {
    protected:
        sol::state lua;
        Entities store;
        Jobs::WorkerPool pool{0};
        const ComponentId position = IdOf<Position>();
        const ComponentId velocity = IdOf<Velocity>();
        const ComponentId mood = MoodType();

        void SetUp() override
        {
            lua.open_libraries();
            RegisterBuiltInTypes();
        }

        /// Runs `body` as update(chunk, dt) over the store; the error, or ""
        std::string Run(const std::string &body, const std::vector<LuaChunkView::Component> &components)
        {
            LuaChunkView view;
            std::string error;
            EXPECT_TRUE(view.Make(lua, components, error)) << error;
            const auto loaded = lua.load("local chunk, dt = ... " + body);
            EXPECT_TRUE(loaded.valid()) << body;
            const sol::protected_function function = loaded;
            EntitySystem system;
            system.name = "test";
            for (const auto &component : components)
            {
                (component.write ? system.writes : system.reads).push_back(component.type);
            }
            system.serial = true;
            std::string failed;
            const int top = lua_gettop(lua);
            system.update = [&](const ChunkView &chunk)
            {
                function.push(lua);
                int status = 0;
                if (!view.Run(chunk, status))
                {
                    const std::string text = lua_tostring(lua, -1);
                    lua_pop(lua, 1);
                    throw std::runtime_error(text);
                }
            };
            system.onError = [&](const std::string &why) { failed = why; };
            store.AddSystem(system);
            store.Run(SystemStage::Fixed, 0.5f, pool);
            store.RemoveSystem("test");
            EXPECT_EQ(lua_gettop(lua), top) << "something was left on the stack";
            return failed;
        }
    };
}

TEST_F(LuaChunkViewTest, MovesEveryEntityOfEveryChunk)
{
    // Several chunks, the last of them shorter: a table that a longer chunk filled is used again
    std::vector<Entity> all;
    store.Create(EntityTemplate().With<Position>({1, 2, 3}).With<Velocity>({2, 4, 6}), 2500, &all);
    EXPECT_EQ(Run(R"(
        chunks = (chunks or 0) + 1
        total = (total or 0) + chunk.count
        assert(#chunk.entities == chunk.count and #chunk.Velocity.x == chunk.count)
        local x, y, vx, vy = chunk.Position.x, chunk.Position.y, chunk.Velocity.x, chunk.Velocity.y
        for i = 1, chunk.count do
            x[i] = x[i] + vx[i] * dt
            y[i] = y[i] + vy[i] * dt
        end
    )", {{"Position", position, true}, {"Velocity", velocity, false}}), "");
    EXPECT_EQ(lua.get<int>("total"), 2500);
    EXPECT_GT(lua.get<int>("chunks"), 1);
    for (const Entity entity : all)
    {
        const Position *at = store.Get<Position>(entity);
        ASSERT_EQ(at->x, 2.0f);
        ASSERT_EQ(at->y, 4.0f);
        ASSERT_EQ(at->z, 3.0f) << "not touched";
    }
}

TEST_F(LuaChunkViewTest, EveryKindOfFieldGoesInAndOut)
{
    const Entity other = store.Create(EntityTemplate().With<Position>());
    const Entity one = store.Create(EntityTemplate().With(mood));
    lua["other"] = EntityToLua(other);
    EXPECT_EQ(Run(R"(
        local mood = chunk.Mood
        assert(mood.anger[1] == 0 and mood.steps[1] == 0 and mood.friendly[1] == 0 and mood.awake[1] == false)
        mood.anger[1], mood.steps[1], mood.friendly[1], mood.awake[1] = 1.5, -7, other, true
        mood.home.y[1] = 9
    )", {{"Mood", mood, true}}), "");
    const auto &now = *static_cast<const Mood *>(store.Get(one, mood));
    EXPECT_EQ(now.anger, 1.5f);
    EXPECT_EQ(now.steps, -7);
    EXPECT_EQ(now.friendly, other);
    EXPECT_EQ(now.home.y, 9.0f);
    EXPECT_TRUE(now.awake);
    EXPECT_EQ(EntityFromLua(EntityToLua(other)), other);
    EXPECT_EQ(EntityToLua(Entity{}), 0);
}

TEST_F(LuaChunkViewTest, NumbersPastAFloatBecomeInfinite)
{
    const Entity one = store.Create(EntityTemplate().With<Position>());
    EXPECT_EQ(Run("chunk.Position.x[1] = 1e300 chunk.Position.y[1] = -1e300 chunk.Position.z[1] = 0/0",
                  {{"Position", position, true}}), "");
    EXPECT_EQ(store.Get<Position>(one)->x, std::numeric_limits<float>::infinity());
    EXPECT_EQ(store.Get<Position>(one)->y, -std::numeric_limits<float>::infinity());
    EXPECT_TRUE(std::isnan(store.Get<Position>(one)->z));
}

TEST_F(LuaChunkViewTest, AnErrorSaysWhatIsWrongAndChangesNothing)
{
    const Entity one = store.Create(EntityTemplate().With<Position>({5, 5, 5}).With<Velocity>().With(mood));
    const std::vector<LuaChunkView::Component> components{
        {"Position", position, true}, {"Velocity", velocity, false}, {"Mood", mood, true}};
    const auto fails = [&](const std::string &body, const std::string &expected)
    {
        const std::string error = Run(body, components);
        EXPECT_NE(error.find(expected), std::string::npos) << body << "\n" << error;
        EXPECT_EQ(store.Get<Position>(one)->x, 5.0f) << body;
    };
    fails("chunk.Position.x[1] = 1 error('mine')", "mine");
    fails("chunk.Position.x[1] = nil", "chunk.Position.x[1] cannot be a nil");
    fails("chunk.Position.x[1] = '7'", "chunk.Position.x[1] cannot be a string");
    fails("chunk.Mood.steps[1] = 0.5", "chunk.Mood.steps[1]");
    fails("chunk.Mood.awake[1] = 1", "chunk.Mood.awake[1]");
    fails("local a = chunk.Scale", "the chunk has no 'Scale'");
    fails("local a = chunk.Position.q", "Position has no field 'q'");
    fails("local a = chunk.Mood.home.q", "Mood.home has no field 'q'");
    fails("chunk.Velocity.x[1] = 3", "it changed chunk.Velocity.x, which it only reads");
    fails("chunk.Velocity.x = {3}", "Velocity.x cannot be set");
    fails("chunk.Position.x = 3", "Position.x cannot be set");
    fails("chunk.Create({})", "chunk:Create");
}

TEST_F(LuaChunkViewTest, AWholeArrayCanBeReplaced)
{
    const Entity one = store.Create(EntityTemplate().With<Position>({5, 5, 5}));
    EXPECT_EQ(Run("chunk.Position.x = { 8 }", {{"Position", position, true}}), "");
    EXPECT_EQ(store.Get<Position>(one)->x, 8.0f);
    // The engine's own table is there again in the next run
    EXPECT_EQ(Run("assert(chunk.Position.x[1] == 8) chunk.Position.x[1] = 9", {{"Position", position, true}}), "");
    EXPECT_EQ(store.Get<Position>(one)->x, 9.0f);
}

TEST_F(LuaChunkViewTest, CommandsAreCarriedOutAfterTheSystem)
{
    std::vector<Entity> all;
    store.Create(EntityTemplate().With<Position>().With<Velocity>(), 3, &all);
    EXPECT_EQ(Run(R"(
        chunk:Destroy(chunk.entities[1])
        chunk:Remove(chunk.entities[2], 'Velocity')
        chunk:Set(chunk.entities[3], 'Lifetime', { seconds = 4 })
        chunk:Create({ Position = { x = 1, z = 3 }, Scale = true, ['luaview.Mood'] = { home = { 1, 2, 3 }, awake = true } }, 2)
        assert(chunk.count == 3)
    )", {{"Position", position, false}}), "");
    EXPECT_FALSE(store.IsAlive(all[0]));
    EXPECT_FALSE(store.Has<Velocity>(all[1]));
    ASSERT_TRUE(store.Has<Lifetime>(all[2]));
    EXPECT_EQ(store.Get<Lifetime>(all[2])->seconds, 4.0f);
    const std::vector made{mood, IdOf<Scale>()};
    ASSERT_EQ(store.CountWith(made), 2u);
    const auto chunks = store.Chunks(std::vector{mood, position});
    const auto &first = *static_cast<const Mood *>(chunks.at(0).Find(mood));
    EXPECT_EQ(first.home.z, 3.0f);
    EXPECT_TRUE(first.awake);
    EXPECT_EQ(chunks.at(0).Read<Position>()[0].z, 3.0f);

    const auto fails = [&](const std::string &body, const std::string &expected)
    {
        const std::string error = Run(body, {{"Position", position, false}});
        EXPECT_NE(error.find(expected), std::string::npos) << body << "\n" << error;
    };
    const std::size_t before = store.Count();
    fails("chunk:Create({ Position = {} }) chunk:Create({ Nobody = true })", "no entity component 'Nobody'");
    fails("chunk:Create({ Position = { q = 1 } })", "Position cannot be that value");
    fails("chunk:Create({ ['luaview.Mood'] = { hue = 1 } })", "luaview.Mood has no field 'hue'");
    fails("chunk:Create({ ['luaview.Mood'] = { steps = 'a' } })", "luaview.Mood.steps cannot be that value");
    fails("chunk:Create({ Position = true }, -1)", "the count");
    fails("chunk:Destroy('one')", "expected an entity");
    EXPECT_EQ(store.Count(), before) << "a failed system's commands are dropped";
}

TEST_F(LuaChunkViewTest, AChunkKeptPastItsSystemCannotBeUsed)
{
    store.Create(EntityTemplate().With<Position>());
    EXPECT_EQ(Run("kept = chunk", {{"Position", position, true}}), "");
    // The view is gone, but the state that held it is not asked for anything: only the error is
    LuaChunkView view;
    std::string error;
    ASSERT_TRUE(view.Make(lua, {{"Position", position, true}}, error));
    const sol::protected_function keep = lua.load("kept = ...");
    EntitySystem system;
    system.name = "keep";
    system.reads = {position};
    system.serial = true;
    system.update = [&](const ChunkView &chunk)
    {
        keep.push(lua);
        int status = 0;
        ASSERT_TRUE(view.Run(chunk, status));
    };
    store.AddSystem(system);
    store.Run(SystemStage::Fixed, 0.5f, pool);
    const sol::protected_function_result used = lua.safe_script("return kept.Position.x", sol::script_pass_on_error);
    ASSERT_FALSE(used.valid());
    const sol::error refused = used;
    EXPECT_NE(std::string(refused.what()).find("only be used while its system runs"), std::string::npos);
    const sol::protected_function_result called =
        lua.safe_script("kept:Destroy(1)", sol::script_pass_on_error);
    ASSERT_FALSE(called.valid());
}

namespace
{
    /// Lua's allocator, that fails once `left` more allocations were made; negative: never
    struct Failing
    {
        lua_Alloc allocate = nullptr;
        void *data = nullptr;
        int left = -1;

        static void *Allocate(void *self, void *block, const std::size_t before, const std::size_t now)
        {
            auto &failing = *static_cast<Failing *>(self);
            if (now > before || (block == nullptr && now > 0))
            {
                if (failing.left == 0)
                {
                    return nullptr;
                }
                failing.left -= failing.left > 0 ? 1 : 0;
            }
            return failing.allocate(failing.data, block, before, now);
        }
    };
}

TEST_F(LuaChunkViewTest, RunningOutOfMemoryAnywhereIsAnErrorAndTheNextRunWorks)
{
    const Entity one = store.Create(EntityTemplate().With<Position>().With(mood));
    const std::vector<LuaChunkView::Component> components{{"Position", position, true}, {"Mood", mood, true}};
    const sol::protected_function function = lua.load(R"(
        local chunk = ...
        chunk.Position.x[1] = chunk.Position.x[1] + 1
        chunk.Mood.home.z[1] = 2
        chunk:Set(chunk.entities[1], 'Tint', { r = 0.5 })
    )");
    Failing failing;
    failing.allocate = lua_getallocf(lua, &failing.data);
    LuaChunkView view;
    int failures = 0;
    bool worked = false;
    EntitySystem system;
    system.name = "memory";
    system.writes = {position, mood};
    system.serial = true;
    system.update = [&](const ChunkView &chunk)
    {
        function.push(lua);
        int status = 0;
        lua_setallocf(lua, &Failing::Allocate, &failing);
        worked = view.Run(chunk, status);
        lua_setallocf(lua, failing.allocate, failing.data);
        if (!worked)
        {
            EXPECT_NE(std::string(lua_tostring(lua, -1)).find("not enough memory"), std::string::npos) << status;
            lua_pop(lua, 1);
            ++failures;
        }
    };
    store.AddSystem(system);
    for (int allocations = 0; allocations < 200 && !worked; ++allocations)
    {
        // New tables each time, or later runs would have nothing left to allocate
        std::string error;
        ASSERT_TRUE(view.Make(lua, components, error)) << error;
        lua_gc(lua, LUA_GCCOLLECT);
        failing.left = allocations;
        store.Set(one, Position{});
        store.Run(SystemStage::Fixed, 0.5f, pool);
        ASSERT_EQ(lua_gettop(lua), 0);
    }
    EXPECT_TRUE(worked);
    EXPECT_GT(failures, 3);
    EXPECT_EQ(store.Get<Position>(one)->x, 1.0f);

    // Making the tables
    worked = false;
    failures = 0;
    for (int allocations = 0; allocations < 500 && !worked; ++allocations)
    {
        std::string error;
        failing.left = allocations;
        lua_setallocf(lua, &Failing::Allocate, &failing);
        worked = view.Make(lua, components, error);
        lua_setallocf(lua, failing.allocate, failing.data);
        failures += worked ? 0 : 1;
        ASSERT_EQ(lua_gettop(lua), 0);
    }
    EXPECT_TRUE(worked);
    EXPECT_GT(failures, 3);
}

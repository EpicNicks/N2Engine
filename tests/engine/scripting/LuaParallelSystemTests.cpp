// Lua entity systems on several threads (issue #563, docs/entities.html#lua-parallel): a Lua state for each thread, without
// the engine, and the same result with any number of them.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/scripting/LuaSandbox.hpp"
#include "scripting/LuaParallelSystem.hpp"

using namespace N2Engine;
using namespace N2Engine::ECS;
using namespace N2Engine::Scripting;

namespace
{
    constexpr SandboxBudget kBudget{.instructions = 5'000'000, .maxMillis = 5000};

    /// `file` as a parallel system that writes Position and reads Velocity
    std::shared_ptr<LuaParallelSystem> Make(const std::string &file, const SandboxBudget &budget = kBudget)
    {
        RegisterBuiltInTypes();
        return std::make_shared<LuaParallelSystem>(
            file, "=test",
            std::vector<LuaChunkView::Component>{{"Position", IdOf<Position>(), true}, {"Velocity", IdOf<Velocity>(), false}},
            budget);
    }

    struct Ran
    {
        std::vector<float> x;            // of every entity, in the store's order
        std::vector<std::string> errors; // one a run at most
        std::size_t states = 0;
    };

    /// `runs` runs over `count` entities whose x is their number, on a pool of `workers`
    Ran RunFile(const std::string &file, const unsigned workers, const int runs = 3, const std::size_t count = 20'000,
            const SandboxBudget &budget = kBudget)
    {
        Ran ran;
        const auto parallel = Make(file, budget);
        parallel->Prepare(1);
        Entities store;
        std::vector<Entity> all;
        store.Create(EntityTemplate().With<Position>().With<Velocity>({1, 2, 3}), count, &all);
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            store.Get<Position>(all[i])->x = static_cast<float>(i);
        }
        EntitySystem system;
        system.name = "test";
        system.writes = {IdOf<Position>()};
        system.reads = {IdOf<Velocity>()};
        system.begin = [&](const unsigned threads) { parallel->Prepare(threads); };
        system.update = [&](const ChunkView &chunk) { parallel->Run(chunk); };
        system.onError = [&](const std::string &why) { ran.errors.push_back(why); };
        store.AddSystem(system);
        Jobs::WorkerPool pool(workers);
        for (int i = 0; i < runs; ++i)
        {
            store.Run(SystemStage::Fixed, 0.5f, pool);
        }
        for (const ChunkView &chunk : store.Chunks(std::vector{IdOf<Position>()}))
        {
            for (const Position &position : chunk.Read<Position>())
            {
                ran.x.push_back(position.x);
            }
        }
        ran.states = parallel->StateCount();
        return ran;
    }

    std::string Update(const std::string &body, const std::string &before = "")
    {
        return before + " return { parallel = true, update = function(chunk, dt) " + body + " end }";
    }

    void ExpectError(const std::string &file, const std::string &expected)
    {
        for (const unsigned workers : {0u, 3u})
        {
            const Ran ran = RunFile(file, workers, 1);
            ASSERT_EQ(ran.errors.size(), 1u) << file;
            EXPECT_NE(ran.errors[0].find(expected), std::string::npos) << file << "\n" << ran.errors[0];
        }
    }
}

TEST(LuaParallelSystemTest, AnyNumberOfThreadsGivesTheSameResult)
{
    // Work that depends on the order of pairs, a table outside update used as scratch, helper functions, and commands
    const std::string file = Update(R"(
        local x, vx = chunk.Position.x, chunk.Velocity.x
        for i = 1, chunk.count do
            scratch[i] = weigh(x[i]) + vx[i] * dt
        end
        for i = 1, chunk.count do
            x[i] = x[i] + sin(scratch[i])
            if chunk.entities[i] % 97 == 0 then
                chunk:Create({ Position = { x = x[i] } })
                chunk:Destroy(chunk.entities[i])
            end
        end
    )", R"(
        local sin = math.sin
        local scratch = {}
        local weights = { one = 0.1, two = 0.7, three = 1e-3, four = 1e5, five = 0.333, six = 7.77 }
        local function weigh(value)
            local sum = 0
            for _, weight in pairs(weights) do sum = sum * 1.1 + value * weight end
            return sum
        end
    )");
    const Ran alone = RunFile(file, 0);
    EXPECT_TRUE(alone.errors.empty()) << alone.errors.front();
    EXPECT_EQ(alone.states, 1u);
    EXPECT_NE(alone.x[5], 5.0f);
    for (const unsigned workers : {1u, 3u, 8u})
    {
        Jobs::WorkerPool pool(workers);
        const Ran ran = RunFile(file, workers);
        EXPECT_TRUE(ran.errors.empty()) << ran.errors.front();
        EXPECT_EQ(ran.states, pool.WorkerCount() + 1);
        EXPECT_EQ(ran.x, alone.x) << workers;
    }
}

TEST(LuaParallelSystemTest, KeepsNothingOutsideUpdate)
{
    ExpectError(Update("total = total + 1", "local total = 0"), "it changed 'total'");
    ExpectError(Update("bump()", "local n = 0 local function bump() n = n + 1 end"), "it changed 'n'");
    ExpectError(Update("total = 1"), "cannot set the global 'total'");
    ExpectError(Update("math.pi = 3"), "cannot set math.'pi'");
    ExpectError(Update("math = nil"), "cannot set the global 'math'");

    // A variable that was changed is put back: each run sees 0
    const Ran ran = RunFile(Update("assert(total == 0, 'seen') total = total + 1", "local total = 0"), 2, 4);
    ASSERT_EQ(ran.errors.size(), 4u);
    for (const std::string &error : ran.errors)
    {
        EXPECT_NE(error.find("it changed 'total'"), std::string::npos) << error;
    }
    // Also when update fails on the way
    const Ran failing = RunFile(Update("local before = total total = 9 error('it was ' .. before)", "local total = 0"), 2, 4);
    for (const std::string &error : failing.errors)
    {
        EXPECT_NE(error.find("it was 0"), std::string::npos) << error;
    }
}

TEST(LuaParallelSystemTest, HasNoEngineAndNoRandomNumbers)
{
    ExpectError(Update("GameObject.Create('x')"), "a parallel system has no 'GameObject'");
    ExpectError(Update("print('x')"), "a parallel system has no 'print'");
    ExpectError(Update("require('x')"), "a parallel system has no 'require'");
    ExpectError(Update("local x = math.random()"), "no math.random");
    ExpectError(Update("getmetatable(_G).__index = nil"), "test:");
    const Ran ran = RunFile(Update("assert(math.floor(2.5) == 2 and ('ab'):upper() == 'AB' and #table.concat({1, 2}) == 2 "
                               "and utf8.len('a') == 1 and type(_G.math) == 'table' and select('#', 1, 2) == 2)"), 2);
    EXPECT_TRUE(ran.errors.empty()) << ran.errors.front();
}

TEST(LuaParallelSystemTest, WhatIsWrongWithTheFileIsSaidBeforeTheFirstRun)
{
    const auto fails = [](const std::string &file, const std::string &expected)
    {
        try
        {
            Make(file)->Prepare(1);
            ADD_FAILURE() << file;
        }
        catch (const std::runtime_error &error)
        {
            EXPECT_NE(std::string(error.what()).find(expected), std::string::npos) << file << "\n" << error.what();
        }
    };
    fails("local up = Vector3(0, 1, 0) " + Update(""), "a parallel system has no 'Vector3'");
    fails("return {", "without the engine API");
    fails("return 3", "no 'update' function");
    fails("while true do end", "budget");
}

TEST(LuaParallelSystemTest, OneThatNeverEndsIsStoppedWithTheRun)
{
    const Ran ran = RunFile(Update("while chunk.count > 0 do end"), 3, 5, 20'000, {.instructions = 100'000, .maxMillis = 5000});
    ASSERT_EQ(ran.errors.size(), 1u) << "the later runs do nothing";
    EXPECT_NE(ran.errors[0].find("it is stopped until"), std::string::npos) << ran.errors[0];
}

TEST(LuaParallelSystemTest, TheStatesGoWithIt)
{
    const int before = LuaSandbox::LiveStates();
    {
        const auto parallel = Make(Update(""));
        parallel->Prepare(4);
        parallel->Prepare(2);
        EXPECT_EQ(LuaSandbox::LiveStates(), before + 4);
    }
    EXPECT_EQ(LuaSandbox::LiveStates(), before);
}

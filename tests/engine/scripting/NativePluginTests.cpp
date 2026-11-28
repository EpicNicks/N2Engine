// Native plugins and Buffer (issue #480; docs/scripting-lua.html#native-plugins). The plugins here are linked into the
// tests (so these run on every platform); where the platform loads libraries, the sample and two broken ones are also
// built as libraries and loaded (N2_SAMPLE_PLUGIN_PATH and the others, tests/engine/CMakeLists.txt). A loaded plugin
// stays loaded, so every test copes with running after any other.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <n2plugin.h>

#include "engine/Logger.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using Plugins::PluginRegistry;
using Scripting::LuaRuntime;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    void EnsureLinkedSample()
    {
        if (PluginRegistry::Instance().Find("n2sample") == nullptr)
        {
            const auto loaded = PluginRegistry::Instance().Register(&n2_plugin_init_n2sample);
            ASSERT_TRUE(loaded.has_value()) << loaded.error();
        }
    }

    /// Runs a chunk that returns a string: "" when everything it checked held, else what did not
    std::string RunLua(const std::string &source)
    {
        const sol::protected_function_result result = LuaRuntime::Instance().RunChunk(source, "native-plugin-test");
        if (!result.valid())
        {
            return "error: " + LuaRuntime::ErrorText(result);
        }
        return result.get<std::string>();
    }

    class NativePluginTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
            EnsureLinkedSample();
        }
    };

    // ----- entry functions the loader must refuse -----

    int ReturnZeroWithoutAnAbi(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->name = "no-abi";
        return 0;
    }

    int NewerAbi(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI + 1u;
        info->name = "newer";
        return 1;
    }

    int Refuses(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        info->abi = N2_PLUGIN_ABI;
        std::snprintf(error, error_capacity, "no licence");
        return 1;
    }

    int BadName(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "../escape";
        return 0;
    }

    int Nothing(void *, const n2_value *, std::uint32_t, n2_value *, char *, std::uint32_t) { return 0; }

    const n2_host *g_refusedHost = nullptr;

    int KeepsTheHostAndRefuses(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        g_refusedHost = host;
        info->abi = N2_PLUGIN_ABI;
        return 1;
    }

    int SameFunctionTwice(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "twice";
        host->register_function(host->context, "f", &Nothing, nullptr);
        host->register_function(host->context, "f", &Nothing, nullptr); // refused, which the plugin ignores
        return 0;
    }

    const n2_host *g_keptHost = nullptr;

    int Echo(void *, const n2_value *args, std::uint32_t count, n2_value *result, char *, std::uint32_t)
    {
        if (count > 0 && args[0].type != N2_TYPE_BUFFER)
        {
            *result = args[0];
        }
        return 0;
    }

    int Echoing(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        g_keptHost = host;
        info->abi = N2_PLUGIN_ABI;
        info->name = "echo-test";
        return host->register_function(host->context, "echo", &Echo, nullptr);
    }

    std::string ErrorOf(const n2_plugin_init_function init)
    {
        const auto loaded = PluginRegistry::Instance().Register(init);
        return loaded.has_value() ? std::string("(loaded)") : loaded.error();
    }

    bool Contains(const std::string &text, const std::string_view part) { return text.find(part) != std::string::npos; }
}

TEST_F(NativePluginTest, ALinkedPluginsFunctionsAreCalledFromLuaOverBuffers)
{
    EXPECT_EQ(RunLua(R"(
        if not Plugins.IsLoaded('n2sample') then return 'not loaded' end
        local sample = Plugins.Get('n2sample')
        local values = Buffer.New('f32', 1000)
        values:Fill(2)
        if sample.sum(values) ~= 2000.0 then return 'sum ' .. tostring(sample.sum(values)) end
        local small = Buffer.New('f32', 3)
        small:FromTable({1, 2, 3})
        if sample.sum_squares(small) ~= 14.0 then return 'sum_squares' end
        local y = Buffer.New('f32', 3)
        y:FromTable({10, 20, 30})
        if sample.saxpy(2, small, y) ~= nil then return 'saxpy returns nothing' end
        if y:Get(1) ~= 12.0 or y:Get(3) ~= 36.0 then return 'saxpy wrote ' .. y:Get(1) end
        return ''
    )"), "");
}

TEST_F(NativePluginTest, WrongArgumentsAreLuaErrorsThatNameTheFunction)
{
    EXPECT_EQ(RunLua(R"(
        local sample = Plugins.Get('n2sample')
        local function fails(part, f, ...)
            local ok, message = pcall(f, ...)
            if ok then return 'no error for ' .. part end
            if not string.find(message, part, 1, true) then return message end
        end
        return fails('n2sample.sum: expects an f32 Buffer', sample.sum, 5)
            or fails('n2sample.sum: expects an f32 Buffer', sample.sum, Buffer.New('f64', 1))
            or fails('a plugin takes nil, booleans, numbers and Buffers', sample.sum, 'text')
            or fails('a plugin takes nil, booleans, numbers and Buffers', sample.sum, {})
            or fails('at most 16 arguments', sample.sum, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17)
            or fails('the buffers differ in size', sample.saxpy, 1, Buffer.New('f32', 1), Buffer.New('f32', 2))
            or ''
    )"), "");
}

TEST_F(NativePluginTest, APluginThatIsNotLoadedIsNil)
{
    EXPECT_EQ(RunLua(R"(
        if Plugins.Get('nothing') ~= nil then return 'Get' end
        if Plugins.IsLoaded('nothing') then return 'IsLoaded' end
        return ''
    )"), "");
}

TEST_F(NativePluginTest, ScalarsCrossBothWaysWithTheirTypes)
{
    if (PluginRegistry::Instance().Find("echo-test") == nullptr)
    {
        ASSERT_EQ(ErrorOf(&Echoing), "(loaded)");
    }
    EXPECT_EQ(RunLua(R"(
        local echo = Plugins.Get('echo-test').echo
        if echo() ~= nil or echo(nil) ~= nil then return 'nil' end
        if echo(true) ~= true or echo(false) ~= false then return 'boolean' end
        if math.type(echo(7)) ~= 'integer' or echo(7) ~= 7 then return 'integer' end
        if math.type(echo(2.5)) ~= 'float' or echo(2.5) ~= 2.5 then return 'float' end
        return ''
    )"), "");

    // The table it kept is still there, but registering is over
    ASSERT_NE(g_keptHost, nullptr);
    EXPECT_NE(g_keptHost->register_function(g_keptHost->context, "late", &Nothing, nullptr), 0);
    EXPECT_EQ(PluginRegistry::Instance().Find("echo-test")->functions.size(), 1u);
}

TEST_F(NativePluginTest, ABufferChecksItsTypeItsRangeAndItsValues)
{
    EXPECT_EQ(RunLua(R"(
        local function fails(part, f, ...)
            local ok, message = pcall(f, ...)
            if ok then return 'no error for ' .. part end
            if not string.find(message, part, 1, true) then return message end
        end
        local f = Buffer.New('f64', 4)
        if #f ~= 4 or f:Type() ~= 'f64' or f:Get(4) ~= 0.0 then return 'new' end
        f:Set(1, 0.1)
        if f:Get(1) ~= 0.1 then return 'f64 keeps a double' end
        local i = Buffer.New('i32', 2)
        i:Set(1, -2147483648)
        i:Set(2, 3.0)
        if i:Get(1) ~= -2147483648 or math.type(i:Get(2)) ~= 'integer' then return 'i32' end
        local u = Buffer.New('u8', 2)
        u:Set(1, 255)
        local t = u:ToTable()
        if #t ~= 2 or t[1] ~= 255 or t[2] ~= 0 then return 'ToTable' end
        if #Buffer.New('f32', 0) ~= 0 then return 'empty' end
        if getmetatable(f) ~= 'Buffer' then return 'metatable' end
        return fails('outside 1 to 4', f.Get, f, 0)
            or fails('outside 1 to 4', f.Get, f, 5)
            or fails('outside 1 to 4', f.Set, f, 5, 1)
            or fails('must be a number', f.Set, f, 1, '2')
            or fails('whole number from 0 to 255', u.Set, u, 1, 256)
            or fails('whole number from 0 to 255', u.Set, u, 1, -1)
            or fails('whole number from', i.Set, i, 1, 1.5)
            or fails('the table has 1 elements and the buffer 2', u.FromTable, u, {1})
            or fails('unknown type', Buffer.New, 'f16', 1)
            or fails('the count must be', Buffer.New, 'f32', -1)
            or fails('the count must be', Buffer.New, 'f64', math.maxinteger)
            or fails('N2Buffer expected', f.Get, {}, 1)
            or ''
    )"), "");
}

TEST_F(NativePluginTest, ABuffersMemoryCountsAgainstTheStatesCap)
{
    const std::size_t before = LuaRuntime::Instance().GetMemoryUsed();
    ASSERT_EQ(RunLua("kept_buffer = Buffer.New('f64', 100000) return ''"), "");
    EXPECT_GE(LuaRuntime::Instance().GetMemoryUsed(), before + 700000u);
    // Past the cap (256 MiB by default): a memory error, which pcall catches
    EXPECT_EQ(RunLua(R"(
        kept_buffer = nil
        local ok = pcall(Buffer.New, 'f64', 100000000)
        return ok and 'made 800 MB' or ''
    )"), "");
}

TEST_F(NativePluginTest, TheLoaderRefusesAPluginItCannotUseAndSaysWhy)
{
    EXPECT_TRUE(Contains(ErrorOf(&ReturnZeroWithoutAnAbi), "did not set the ABI"));
    const std::string newer = ErrorOf(&NewerAbi);
    EXPECT_TRUE(Contains(newer, "built for plugin ABI 2") && Contains(newer, "supports up to 1")) << newer;
    EXPECT_TRUE(Contains(ErrorOf(&Refuses), "it refused to start: no licence"));
    EXPECT_TRUE(Contains(ErrorOf(&BadName), "its name must be"));
    EXPECT_TRUE(Contains(ErrorOf(&SameFunctionTwice), "registered twice"));
    EXPECT_EQ(PluginRegistry::Instance().Find("twice"), nullptr) << "nothing of a refused plugin stays";
    EXPECT_TRUE(Contains(ErrorOf(&n2_plugin_init_n2sample), "already loaded"));
    EXPECT_TRUE(Contains(ErrorOf(nullptr), "no entry function"));
}

// A second load of a loaded library runs its entry again, so a plugin can end up holding the table of a refused start
TEST_F(NativePluginTest, TheHostTableOfARefusedPluginStaysUsable)
{
    EXPECT_TRUE(Contains(ErrorOf(&KeepsTheHostAndRefuses), "it refused to start"));
    ASSERT_NE(g_refusedHost, nullptr);
    EXPECT_EQ(g_refusedHost->struct_size, sizeof(n2_host));
    EXPECT_EQ(g_refusedHost->abi, N2_PLUGIN_ABI);
    g_refusedHost->log(g_refusedHost->context, N2_LOG_INFO, "after the refusal");
    EXPECT_NE(g_refusedHost->register_function(g_refusedHost->context, "late", &Nothing, nullptr), 0);
}

#ifdef N2_SAMPLE_PLUGIN_PATH

TEST_F(NativePluginTest, ASharedLibraryIsLoadedAndCalledFromLua)
{
    if (PluginRegistry::Instance().Find("n2sample_shared") == nullptr)
    {
        const auto loaded = PluginRegistry::Instance().Load(std::filesystem::path(N2_SAMPLE_PLUGIN_PATH));
        ASSERT_TRUE(loaded.has_value()) << loaded.error();
        EXPECT_EQ((*loaded)->name, "n2sample_shared");
        EXPECT_EQ((*loaded)->version, "1.0");
        EXPECT_EQ((*loaded)->functions.size(), 3u);
    }
    EXPECT_EQ(RunLua(R"(
        local values = Buffer.New('f32', 4)
        values:Fill(1.5)
        local total = Plugins.Get('n2sample_shared').sum(values)
        return total == 6.0 and '' or tostring(total)
    )"), "");
    const auto again = PluginRegistry::Instance().Load(std::filesystem::path(N2_SAMPLE_PLUGIN_PATH));
    ASSERT_FALSE(again.has_value());
    EXPECT_TRUE(Contains(again.error(), "already loaded")) << again.error();
}

TEST_F(NativePluginTest, ALibraryThatCannotBeAPluginIsRefusedWithTheReason)
{
    const auto errorOf = [](const std::filesystem::path &path)
    {
        const auto loaded = PluginRegistry::Instance().Load(path);
        return loaded.has_value() ? std::string("(loaded)") : loaded.error();
    };
    const std::string noEntry = errorOf(N2_NO_ENTRY_PLUGIN_PATH);
    EXPECT_TRUE(Contains(noEntry, "does not export n2_plugin_init")) << noEntry;
    const std::string future = errorOf(N2_FUTURE_ABI_PLUGIN_PATH);
    EXPECT_TRUE(Contains(future, "built for plugin ABI 2")) << future;
    const std::string relative = errorOf(std::filesystem::path("n2sample.dll"));
    EXPECT_TRUE(Contains(relative, "must be absolute")) << relative;
    const std::filesystem::path folder = std::filesystem::temp_directory_path();
    const std::string missing = errorOf(folder / "n2engine_no_such_plugin.bin");
    EXPECT_TRUE(Contains(missing, "no such file")) << missing;
    const std::filesystem::path text = folder / "n2engine_not_a_library.bin";
    std::ofstream(text) << "this is not a library";
    const std::string notALibrary = errorOf(text);
    EXPECT_TRUE(Contains(notALibrary, "can't be loaded")) << notALibrary;
    std::error_code ignored;
    std::filesystem::remove(text, ignored);
}

#endif

// What a kernel costs in Lua and in a plugin, for docs/scripting-lua.html#native-plugins-bench: the sum of squares of
// 100,000 numbers. Nothing judges a time; the answers must agree. Skipped with assertions on.
TEST_F(NativePluginTest, BenchSumOfSquares)
{
#ifndef NDEBUG
    GTEST_SKIP() << "timings are read from optimised builds only";
#endif
    constexpr int kCount = 100000;
    ASSERT_EQ(RunLua(R"(
        bench_table, bench_buffer = {}, Buffer.New('f32', 100000)
        for i = 1, 100000 do
            bench_table[i] = i % 10
            bench_buffer:Set(i, i % 10)
        end
        return ''
    )"), "");
    const auto measure = [](const char *name, const std::string &body)
    {
        std::vector<double> times;
        for (int repeat = 0; repeat < 9; ++repeat)
        {
            const auto start = std::chrono::steady_clock::now();
            const std::string wrong = RunLua(body);
            times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
            EXPECT_EQ(wrong, "") << name;
        }
        std::ranges::sort(times);
        std::printf("[BENCH-PLUGIN] case=%s n=%d median_us=%.1f\n", name, kCount, times[times.size() / 2]);
        std::fflush(stdout);
    };
    // 10,000 of each of 0 to 9: 10,000 * 285
    measure("lua-table", R"(
        local t, total = bench_table, 0.0
        for i = 1, #t do total = total + t[i] * t[i] end
        return total == 2850000.0 and '' or tostring(total)
    )");
    measure("lua-buffer", R"(
        local b, total = bench_buffer, 0.0
        for i = 1, #b do
            local v = b:Get(i)
            total = total + v * v
        end
        return total == 2850000.0 and '' or tostring(total)
    )");
    measure("plugin", R"(
        local total = Plugins.Get('n2sample').sum_squares(bench_buffer)
        return total == 2850000.0 and '' or tostring(total)
    )");
    ASSERT_EQ(RunLua("bench_table, bench_buffer = nil, nil return ''"), "");
}

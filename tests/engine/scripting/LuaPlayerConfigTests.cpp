#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <math/UUID.hpp>

#include "engine/Application.hpp"
#include "engine/config/PlayerConfig.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;
namespace fs = std::filesystem;

// PlayerConfig from Lua: reading and writing player.json
class LuaPlayerConfigTest : public ::testing::Test
{
protected:
    fs::path _root;

    void SetUp() override
    {
        ASSERT_TRUE(LuaRuntime::Instance().Initialize());
        _root = fs::temp_directory_path() /
                ("n2engine_lua_player_config_" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(_root / "assets");
        IO::ResourceUUID::Initialize(Math::UUID::Random());
        IO::ResourceLoader::Instance().Initialize(_root, _root / "user");
        Config::SetPlayerStartup({});
    }

    void TearDown() override
    {
        Config::SetPlayerStartup({});
        std::error_code error;
        fs::remove_all(_root, error);
    }

    static bool Check(const std::string &code)
    {
        const sol::protected_function_result result =
            LuaRuntime::Instance().GetState().safe_script(code, sol::script_pass_on_error);
        if (!result.valid())
        {
            const sol::error err = result;
            ADD_FAILURE() << "Lua error: " << err.what() << "\nin: " << code;
            return false;
        }
        return result.get<bool>();
    }
};

TEST_F(LuaPlayerConfigTest, SavesToTheUserFolderAndReadsItBack)
{
    EXPECT_TRUE(Check("return next(PlayerConfig.Get()) == nil"));
    EXPECT_TRUE(Check("local ok = PlayerConfig.SetRenderer('opengl') return ok"));
    EXPECT_TRUE(Check("local ok = PlayerConfig.SetVSync(false) return ok"));
    EXPECT_TRUE(Check("local c = PlayerConfig.Get() return c.renderer == 'opengl' and c.vsync == false"));
    EXPECT_TRUE(fs::is_regular_file(_root / "user" / "player.json"));
    EXPECT_TRUE(Check("PlayerConfig.SetRenderer(nil) return PlayerConfig.Get().renderer == nil"));
}

TEST_F(LuaPlayerConfigTest, TheMaximumFrameRateIsSavedAndApplied)
{
    EXPECT_TRUE(Check("return (PlayerConfig.SetMaxFrameRate(120))"));
    EXPECT_EQ(Application::GetInstance().GetMaxFrameRate(), 120);
    EXPECT_TRUE(Check("return PlayerConfig.Get().maxFrameRate == 120"));
    EXPECT_TRUE(Check("local ok, why = PlayerConfig.SetMaxFrameRate(2) return not ok and why ~= nil"));
    EXPECT_TRUE(Check("local ok = PlayerConfig.SetMaxFrameRate(-1) return not ok"));
    EXPECT_TRUE(Check("return PlayerConfig.Get().maxFrameRate == 120"));
    EXPECT_TRUE(Check("PlayerConfig.SetMaxFrameRate(nil) return PlayerConfig.Get().maxFrameRate == nil"));
    EXPECT_EQ(Application::GetInstance().GetMaxFrameRate(), 120) << "nil forgets the setting; this run keeps its own";
    EXPECT_TRUE(Check("return (PlayerConfig.SetMaxFrameRate(0))"));
    EXPECT_EQ(Application::GetInstance().GetMaxFrameRate(), 0);
}

TEST_F(LuaPlayerConfigTest, RefusesUnknownNames)
{
    EXPECT_TRUE(Check("local ok, why = PlayerConfig.SetRenderer('directx') return not ok and why ~= nil"));
    EXPECT_TRUE(Check("local ok = PlayerConfig.SetWindowMode('huge') return not ok"));
    EXPECT_FALSE(fs::exists(_root / "user" / "player.json"));
}

TEST_F(LuaPlayerConfigTest, KeepsACopyOfAFileItCannotRead)
{
    fs::create_directories(_root / "user");
    std::ofstream(_root / "user" / "player.json") << "renderer=vulkan";
    EXPECT_TRUE(Check("local ok = PlayerConfig.SetRenderer('software') return ok"));
    EXPECT_TRUE(fs::is_regular_file(_root / "user" / "player.json.bak"));
    EXPECT_TRUE(Check("return PlayerConfig.Get().renderer == 'software'"));
}

TEST_F(LuaPlayerConfigTest, ARestartIsNeededWhenTheNextStartWouldDiffer)
{
    const fs::path file = _root / "named.json";
    Config::SetPlayerStartup({
        .configFile = file,
        .projectRenderer = "opengl",
        .source = Config::RendererSource::Project,
        .requested = Config::ApplicationOptions::RenderBackend::OPENGL,
    });
    EXPECT_TRUE(Check("return PlayerConfig.GetRendererSource() == 'project'"));
    EXPECT_TRUE(Check("return not PlayerConfig.IsRestartRequired()"));
    EXPECT_TRUE(Check("PlayerConfig.SetRenderer('software') return PlayerConfig.IsRestartRequired()"));
    EXPECT_TRUE(fs::is_regular_file(file)) << "the named file, not the user folder's";
    // "auto" starts OpenGL, which is what is running
    EXPECT_TRUE(Check("PlayerConfig.SetRenderer('auto') return not PlayerConfig.IsRestartRequired()"));
}

TEST_F(LuaPlayerConfigTest, ARendererFromTheCommandLineNeverNeedsARestart)
{
    Config::SetPlayerStartup({
        .source = Config::RendererSource::CommandLine,
        .requested = Config::ApplicationOptions::RenderBackend::OPENGL,
    });
    EXPECT_TRUE(Check("PlayerConfig.SetRenderer('software') return not PlayerConfig.IsRestartRequired()"));
}

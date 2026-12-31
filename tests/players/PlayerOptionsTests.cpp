#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <string_view>
#include <system_error>
#include <vector>

#include "PlayerOptions.hpp"

using namespace N2Engine::Player;

namespace
{
    auto Parse(const std::initializer_list<std::string_view> args)
    {
        const std::vector<std::string_view> list(args);
        return ParsePlayerArguments(list);
    }
}

TEST(PlayerOptionsTest, NoArgumentsMeansTheDefaults)
{
    const auto options = Parse({});
    ASSERT_TRUE(options.has_value());
    EXPECT_TRUE(options->projectDir.empty());
    EXPECT_EQ(options->renderBackend, RenderBackend::SOFTWARE);
    EXPECT_FALSE(options->consoleLog);
    EXPECT_FALSE(options->frames.has_value());
    EXPECT_FALSE(options->help);
}

TEST(PlayerOptionsTest, ReadsTheGameFolderAndEveryOption)
{
    const auto options = Parse({"some/game", "--renderer", "opengl", "--console-log", "--frames", "60"});
    ASSERT_TRUE(options.has_value()) << options.error();
    EXPECT_EQ(options->projectDir, std::filesystem::path("some/game"));
    EXPECT_EQ(options->renderBackend, RenderBackend::OPENGL);
    EXPECT_TRUE(options->consoleLog);
    ASSERT_TRUE(options->frames.has_value());
    EXPECT_EQ(*options->frames, 60);
}

TEST(PlayerOptionsTest, AcceptsTheEqualsForm)
{
    const auto options = Parse({"--renderer=vulkan", "--frames=3"});
    ASSERT_TRUE(options.has_value()) << options.error();
    EXPECT_EQ(options->renderBackend, RenderBackend::VULKAN);
    EXPECT_EQ(*options->frames, 3);
}

TEST(PlayerOptionsTest, Help)
{
    const auto options = Parse({"--help"});
    ASSERT_TRUE(options.has_value());
    EXPECT_TRUE(options->help);
    EXPECT_NE(PlayerUsage("n2player").find("--renderer"), std::string::npos);
}

TEST(PlayerOptionsTest, RejectsAnUnknownRenderer)
{
    const auto options = Parse({"--renderer", "metal"});
    ASSERT_FALSE(options.has_value());
    EXPECT_NE(options.error().find("metal"), std::string::npos);
}

TEST(PlayerOptionsTest, RejectsAMissingValue)
{
    EXPECT_FALSE(Parse({"--renderer"}).has_value());
    EXPECT_FALSE(Parse({"--frames"}).has_value());
}

TEST(PlayerOptionsTest, RejectsFramesThatAreNotAPositiveWholeNumber)
{
    for (const std::string_view bad : {"0", "-1", "ten", "5x", "", "99999999999"})
    {
        const std::vector<std::string_view> args{"--frames", bad};
        EXPECT_FALSE(ParsePlayerArguments(args).has_value()) << bad;
    }
}

TEST(PlayerOptionsTest, RejectsUnknownOptionsAndASecondFolder)
{
    EXPECT_FALSE(Parse({"--fullscreen"}).has_value());
    EXPECT_FALSE(Parse({"-x"}).has_value());
    const auto twoFolders = Parse({"a", "b"});
    ASSERT_FALSE(twoFolders.has_value());
    EXPECT_NE(twoFolders.error().find("More than one"), std::string::npos);
}

TEST(PlayerOptionsTest, HeadlessRunsTheSoftwareRendererWithoutAWindow)
{
    EXPECT_FALSE(Parse({})->headless);
    const auto headless = Parse({"--headless", "--frames", "60"});
    ASSERT_TRUE(headless.has_value()) << headless.error();
    EXPECT_TRUE(headless->headless);
    EXPECT_EQ(headless->renderBackend, RenderBackend::SOFTWARE);
    EXPECT_TRUE(Parse({"--headless", "--renderer", "software"}).has_value());
    const auto withGpu = Parse({"--headless", "--renderer", "opengl"});
    ASSERT_FALSE(withGpu.has_value());
    EXPECT_NE(withGpu.error().find("software renderer only"), std::string::npos) << withGpu.error();
    EXPECT_NE(PlayerUsage("n2player").find("--headless"), std::string::npos);
}

TEST(PlayerOptionsTest, RendererTitles)
{
    EXPECT_EQ(RenderBackendTitle(RenderBackend::OPENGL), "OpenGL");
    EXPECT_EQ(RenderBackendTitle(RenderBackend::VULKAN), "Vulkan");
    EXPECT_EQ(RenderBackendTitle(RenderBackend::SOFTWARE), "software");
}

TEST(PlayerOptionsTest, ARendererGivenIsRemembered)
{
    EXPECT_FALSE(Parse({})->rendererGiven);
    // Naming the default still counts: it wins over the config file
    EXPECT_TRUE(Parse({"--renderer", "software"})->rendererGiven);
}

TEST(PlayerOptionsTest, ReadsTheConfigFile)
{
    EXPECT_FALSE(Parse({})->configFile.has_value());
    const auto spaced = Parse({"--config", "my.json"});
    ASSERT_TRUE(spaced.has_value()) << spaced.error();
    EXPECT_EQ(*spaced->configFile, std::filesystem::path("my.json"));
    const auto joined = Parse({"--config=dir/my.json"});
    ASSERT_TRUE(joined.has_value()) << joined.error();
    EXPECT_EQ(*joined->configFile, std::filesystem::path("dir/my.json"));
    EXPECT_NE(PlayerUsage("n2player").find("--config"), std::string::npos);
}

TEST(PlayerOptionsTest, RejectsAConfigWithoutAFile)
{
    EXPECT_FALSE(Parse({"--config"}).has_value());
    EXPECT_FALSE(Parse({"--config="}).has_value());
    EXPECT_FALSE(Parse({"--config", "--console-log"}).has_value());
}

// Where the game is (build targets stage 4; docs/packs.html): a folder, a pack named directly, or the pack beside a
// missing folder
namespace
{
    struct FakeDisk
    {
        std::vector<std::filesystem::path> folders;
        std::vector<std::filesystem::path> files;

        GameLocation Resolve(const std::filesystem::path &arg) const
        {
            return ResolveGame(
                arg, [&](const std::filesystem::path &p) { return std::ranges::find(folders, p) != folders.end(); },
                [&](const std::filesystem::path &p) { return std::ranges::find(files, p) != files.end(); });
        }
    };
}

TEST(PlayerOptionsTest, AGameIsAFolderOrAPack)
{
    const std::filesystem::path dir = std::filesystem::path("pkg");
    // The folder on disk: no pack
    FakeDisk folder{{dir / "game"}, {dir / "game.n2pack"}};
    EXPECT_EQ(folder.Resolve(dir / "game").projectDir, dir / "game");
    EXPECT_TRUE(folder.Resolve(dir / "game").pack.empty()) << "an unpacked folder wins over a pack beside it";

    // No folder, a pack beside where it would be: mounted there
    FakeDisk packed{{}, {dir / "game.n2pack"}};
    const GameLocation game = packed.Resolve(dir / "game");
    EXPECT_EQ(game.projectDir, dir / "game");
    EXPECT_EQ(game.pack, dir / "game.n2pack");

    // The pack named directly
    const GameLocation named = packed.Resolve(dir / "game.n2pack");
    EXPECT_EQ(named.projectDir, dir / "game");
    EXPECT_EQ(named.pack, dir / "game.n2pack");

    // Neither: the folder, which the project load then reports as missing
    FakeDisk none;
    EXPECT_EQ(none.Resolve(dir / "game").projectDir, dir / "game");
    EXPECT_TRUE(none.Resolve(dir / "game").pack.empty());
}

TEST(PlayerOptionsTest, APackagedGamesPluginsAreBesideTheExecutableAndAProjectsAreInIt)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "n2-player-plugin-folders";
    const std::filesystem::path executable = root / "package";
    const std::filesystem::path project = root / "project";
    std::error_code error;
    std::filesystem::create_directories(executable / "game", error);
    ASSERT_FALSE(error) << error.message();
    std::filesystem::create_directories(project, error);
    ASSERT_FALSE(error) << error.message();

    // A pack, wherever it is: never a place inside it, or beside it
    const std::filesystem::path defaultGame = executable / "game";
    const PluginFolders packed =
        ResolvePluginFolders({root / "else" / "game", root / "else" / "game.n2pack"}, executable, defaultGame);
    EXPECT_EQ(packed.packageDirectory, executable);
    EXPECT_TRUE(packed.projectDirectory.empty());

    // A folder package: the game folder beside the executable, however it is spelled
    for (const std::filesystem::path &spelling : {executable / "game", executable / "." / "game" / ""})
    {
        const PluginFolders folder = ResolvePluginFolders({spelling, {}}, executable, defaultGame);
        EXPECT_EQ(folder.packageDirectory, executable) << spelling.generic_string();
        EXPECT_TRUE(folder.projectDirectory.empty()) << spelling.generic_string();
    }

    // A project folder run as it is: its own plugins folder, and nothing beside the executable
    const PluginFolders unpackaged = ResolvePluginFolders({project, {}}, executable, defaultGame);
    EXPECT_TRUE(unpackaged.packageDirectory.empty());
    EXPECT_EQ(unpackaged.projectDirectory, project);

    // The executable's folder unknown: another folder is still a project
    const PluginFolders unknown = ResolvePluginFolders({project, {}}, {}, defaultGame);
    EXPECT_TRUE(unknown.packageDirectory.empty());
    EXPECT_EQ(unknown.projectDirectory, project);

    // Unknown, and the game is the folder the player takes by default (guessed from argv0): a package, with nowhere to
    // look. Nothing is loaded from inside it
    for (const std::filesystem::path &spelling : {defaultGame, executable / "." / "game" / ""})
    {
        const PluginFolders guessed = ResolvePluginFolders({spelling, {}}, {}, defaultGame);
        EXPECT_TRUE(guessed.packageDirectory.empty()) << spelling.generic_string();
        EXPECT_TRUE(guessed.projectDirectory.empty()) << spelling.generic_string();
    }

    std::filesystem::remove_all(root, error);
}

// ----- --scene, --fixed-fps and the profiler's options (docs/profiler.html#player) -----

TEST(PlayerOptionsTest, AProfileCountsItsFramesAfterTheWarmUp)
{
    const auto options = Parse({"game", "--profile", "out.n2prof", "--frames", "200", "--warmup", "10", "--fixed-fps", "60",
                                "--scene", "res://scenes/b.scene", "--headless"});
    ASSERT_TRUE(options.has_value()) << options.error();
    EXPECT_TRUE(options->profile.Given());
    EXPECT_EQ(options->profile.file, "out.n2prof");
    EXPECT_EQ(options->profile.request.frames, 200u);
    EXPECT_EQ(options->profile.request.warmupFrames, 10u);
    EXPECT_EQ(options->fixedFps, 60);
    EXPECT_EQ(options->scene, "res://scenes/b.scene");
    EXPECT_FALSE(options->inputFile.has_value());
    EXPECT_EQ(Parse({"game", "--input", "keys.json"})->inputFile, "keys.json");
}

TEST(PlayerOptionsTest, RefusesASceneOrARateThatMakesNoSense)
{
    EXPECT_FALSE(Parse({"--scene", "level2"}).has_value());
    EXPECT_FALSE(Parse({"--scene", "res://a.lua"}).has_value());
    EXPECT_FALSE(Parse({"--fixed-fps", "0"}).has_value());
    EXPECT_FALSE(Parse({"--fixed-fps", "60x"}).has_value());
    EXPECT_FALSE(Parse({"--input"}).has_value());
    EXPECT_FALSE(Parse({"--warmup", "10"}).has_value()) << "without --profile";
    EXPECT_FALSE(Parse({"--profile"}).has_value());
}

// A project's plugin list and where its plugins are loaded from (issue #480; docs/scripting-lua.html#native-plugins).
// A loaded plugin stays loaded, so each test uses names of its own.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <n2plugin.h>

#include "engine/Logger.hpp"
#include "engine/io/ProjectFile.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/ProjectPlugins.hpp"

using namespace N2Engine;
using Plugins::LinkedPlugin;
using Plugins::LoadGamePlugins;
using Plugins::LoadProjectPlugins;
using Plugins::PluginRegistry;
using Plugins::ReadProjectPluginList;

namespace
{
    int StartsAsListed(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "listed-linked";
        return 0;
    }

    int CallsItselfSomethingElse(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "another-name";
        return 0;
    }

    IO::ProjectFile ProjectWithBuild(nlohmann::json build)
    {
        IO::ProjectFile project;
        project.unknownKeys["build"] = std::move(build);
        return project;
    }

    TEST(ProjectPluginsTest, AProjectWithoutTheKeyListsNone)
    {
        const auto none = ReadProjectPluginList(IO::ProjectFile{});
        ASSERT_TRUE(none.has_value()) << none.error();
        EXPECT_TRUE(none->empty());

        const auto other = ReadProjectPluginList(ProjectWithBuild({{"strictFp", true}}));
        ASSERT_TRUE(other.has_value()) << other.error();
        EXPECT_TRUE(other->empty());
    }

    TEST(ProjectPluginsTest, TheListIsReadInOrder)
    {
        const auto names = ReadProjectPluginList(ProjectWithBuild({{"plugins", nlohmann::json::array({"b", "a-1_x"})}}));
        ASSERT_TRUE(names.has_value()) << names.error();
        EXPECT_EQ(*names, (std::vector<std::string>{"b", "a-1_x"}));
    }

    TEST(ProjectPluginsTest, ABadListIsRefusedWithTheKey)
    {
        const std::vector<nlohmann::json> bad = {
            nlohmann::json("text"),
            {{"plugins", "a"}},
            {{"plugins", nlohmann::json::array({1})}},
            {{"plugins", nlohmann::json::array({"../escape"})}},
            {{"plugins", nlohmann::json::array({""})}},
            {{"plugins", nlohmann::json::array({"a", "A"})}},
            {{"plugins", std::vector<std::string>(Plugins::MaxProjectPlugins + 1, "a")}},
        };
        for (const nlohmann::json &build : bad)
        {
            const auto names = ReadProjectPluginList(ProjectWithBuild(build));
            ASSERT_FALSE(names.has_value()) << build.dump();
            EXPECT_NE(names.error().find("build"), std::string::npos) << names.error();
        }
    }

    TEST(ProjectPluginsTest, ALinkedPluginIsRegisteredOnceUnderItsListedName)
    {
        const std::array linked = {LinkedPlugin{"listed-linked", &StartsAsListed}};
        const std::vector<std::string> names = {"listed-linked"};
        for (int pass = 0; pass < 2; ++pass)
        {
            const auto report = LoadProjectPlugins(names, {.linked = linked});
            EXPECT_EQ(report.loaded, names);
            EXPECT_TRUE(report.failed.empty()) << report.failed.front().reason;
        }
        EXPECT_NE(PluginRegistry::Instance().Find("listed-linked"), nullptr);
    }

    TEST(ProjectPluginsTest, APluginWithAnotherNameThanListedIsNotLoaded)
    {
        const std::array linked = {LinkedPlugin{"expected-name", &CallsItselfSomethingElse}};
        const std::vector<std::string> names = {"expected-name"};
        const auto report = LoadProjectPlugins(names, {.linked = linked});
        EXPECT_TRUE(report.loaded.empty());
        ASSERT_EQ(report.failed.size(), 1u);
        EXPECT_NE(report.failed[0].reason.find("another-name"), std::string::npos) << report.failed[0].reason;
        EXPECT_EQ(PluginRegistry::Instance().Find("another-name"), nullptr);
    }

    TEST(ProjectPluginsTest, MissingAndBadNamesAreReportedAndTheRestStillLoad)
    {
        const std::array linked = {LinkedPlugin{"listed-linked", &StartsAsListed}};
        const std::vector<std::string> names = {"../escape", "nowhere-to-be-found", "listed-linked"};
        const auto report = LoadProjectPlugins(
            names, {.linked = linked, .projectDirectory = std::filesystem::temp_directory_path() / "n2-no-such-project"});
        EXPECT_EQ(report.loaded, (std::vector<std::string>{"listed-linked"}));
        ASSERT_EQ(report.failed.size(), 2u);
        EXPECT_EQ(report.failed[0].name, "../escape");
        EXPECT_EQ(report.failed[1].name, "nowhere-to-be-found");
        EXPECT_FALSE(report.failed[1].reason.empty());
    }

    // Owner decision 6 (2026-11-30) and review finding: names that are no file name on Windows, or that would shadow a
    // system or engine library beside a packaged game, are refused wherever a plugin name is checked
    TEST(ProjectPluginsTest, DeviceAndSystemLibraryNamesAreRefusedWithTheReason)
    {
        for (const std::string name : {"CON", "con", "Prn", "AUX", "nul", "COM0", "com1", "Com9", "LPT1", "lpt9"})
        {
            EXPECT_FALSE(PluginRegistry::IsPluginName(name)) << name;
            EXPECT_NE(PluginRegistry::ReservedNameReason(name).find("Windows device name"), std::string_view::npos)
                << name;
        }
        for (const std::string name :
             {"version", "WinMM", "dbghelp", "dxgi", "d3d11", "D3D12", "opengl32", "vulkan-1", "xinput1_3", "xinput1_4",
              "dinput8", "kernel32", "user32", "ntdll", "msvcrt", "vcruntime140", "ucrtbase", "libc", "libm", "libdl",
              "libpthread", "c", "m", "PhysX_64", "OpenAL32"})
        {
            EXPECT_FALSE(PluginRegistry::IsPluginName(name)) << name;
            EXPECT_NE(PluginRegistry::ReservedNameReason(name).find("system or engine library"), std::string_view::npos)
                << name;
        }
        for (const std::string name : {"console", "com10", "com", "lpt", "nullable", "versions", "my-version", "d3d11x",
                                       "n2sample", "a", "kernel"})
        {
            EXPECT_TRUE(PluginRegistry::IsPluginName(name)) << name;
            EXPECT_TRUE(PluginRegistry::ReservedNameReason(name).empty()) << name;
        }
        // The list is lower-case plugin names, so comparing without case finds each
        for (const std::string_view library : PluginRegistry::ReservedLibraryNames())
        {
            EXPECT_TRUE(std::ranges::none_of(library, [](const char c) { return c >= 'A' && c <= 'Z'; })) << library;
            EXPECT_FALSE(PluginRegistry::IsPluginName(library)) << library;
        }

        // A project's list names the entry and the reason
        const auto listed =
            ReadProjectPluginList(ProjectWithBuild({{"plugins", nlohmann::json::array({"fine", "Kernel32"})}}));
        ASSERT_FALSE(listed.has_value());
        EXPECT_NE(listed.error().find("build.plugins: 'Kernel32'"), std::string::npos) << listed.error();
        EXPECT_NE(listed.error().find("shadow"), std::string::npos) << listed.error();
        const auto device = ReadProjectPluginList(ProjectWithBuild({{"plugins", nlohmann::json::array({"nul"})}}));
        ASSERT_FALSE(device.has_value());
        EXPECT_NE(device.error().find("device name"), std::string::npos) << device.error();

        // The loader refuses one too, whoever made the list
        const std::vector<std::string> names = {"NUL"};
        const auto report =
            LoadProjectPlugins(names, {.projectDirectory = std::filesystem::temp_directory_path() / "n2-no-such-project"});
        ASSERT_EQ(report.failed.size(), 1u);
        EXPECT_NE(report.failed[0].reason.find("device name"), std::string::npos) << report.failed[0].reason;
    }

    /// A file where a plugin's library belongs that is no library: the loader fails on it, after the path checks
    void WriteNotALibrary(const std::filesystem::path &file)
    {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << "this is not a library";
    }

    // Review finding (#501): the library's real path must stay inside plugins/<name>/, whatever links the folder holds.
    // Making a symbolic link needs a privilege Windows gives few accounts: the test is skipped where it can't make one.
    TEST(ProjectPluginsTest, ALibraryWhoseRealPathLeavesItsPluginFolderIsRefused)
    {
        if (!PluginRegistry::LoadsLibraries() || Plugins::PluginPlatformFolder().empty())
        {
            GTEST_SKIP() << "this platform loads no plugin libraries";
        }
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "n2-project-plugins-links";
        std::error_code error;
        fs::remove_all(root, error);
        const fs::path project = root / "project";
        const fs::path outside = root / "outside";
        const auto library = [](const fs::path &folder, const std::string &name)
        { return folder / "bin" / std::string(Plugins::PluginPlatformFolder()) / Plugins::PluginLibraryFileName(name); };

        // The plugin's folder is a link to a folder outside the project
        WriteNotALibrary(library(outside, "linked-folder"));
        fs::create_directories(project / "plugins", error);
        fs::create_directory_symlink(outside, project / "plugins" / "linked-folder", error);
        if (error)
        {
            fs::remove_all(root, error);
            GTEST_SKIP() << "can't make a symbolic link here: " << error.message();
        }
        // The library file is a link to a file outside the project
        fs::create_directories(library(project / "plugins" / "linked-file", "linked-file").parent_path());
        WriteNotALibrary(outside / "elsewhere.bin");
        fs::create_symlink(outside / "elsewhere.bin", library(project / "plugins" / "linked-file", "linked-file"), error);
        ASSERT_FALSE(error) << error.message();
        // A plain folder: refused by the loader (no library), not by the path check
        WriteNotALibrary(library(project / "plugins" / "plain", "plain"));

        const std::vector<std::string> names = {"linked-folder", "linked-file", "plain"};
        const auto report = LoadProjectPlugins(names, {.projectDirectory = project});
        EXPECT_TRUE(report.loaded.empty());
        ASSERT_EQ(report.failed.size(), 3u);
        EXPECT_NE(report.failed[0].reason.find("leads outside the project's plugins/linked-folder/ folder"),
                  std::string::npos)
            << report.failed[0].reason;
        EXPECT_NE(report.failed[1].reason.find("leads outside the project's plugins/linked-file/ folder"),
                  std::string::npos)
            << report.failed[1].reason;
        EXPECT_EQ(report.failed[2].reason.find("leads outside"), std::string::npos) << report.failed[2].reason;

        // The project folder itself may be reached through a link: its plugins are still inside it
        fs::create_directory_symlink(project, root / "project-link", error);
        ASSERT_FALSE(error) << error.message();
        const std::vector<std::string> plain = {"plain"};
        const auto throughLink = LoadProjectPlugins(plain, {.projectDirectory = root / "project-link"});
        ASSERT_EQ(throughLink.failed.size(), 1u);
        EXPECT_EQ(throughLink.failed[0].reason.find("leads outside"), std::string::npos) << throughLink.failed[0].reason;
        fs::remove_all(root, error);
    }

    TEST(ProjectPluginsTest, AGameLoadsWhatItListsAndGoesOnWithoutWhatFails)
    {
        const std::array linked = {LinkedPlugin{"listed-linked", &StartsAsListed}};
        std::vector<std::string> errors;
        const auto subscription = Logger::logEvent += [&errors](const std::string_view line, const Logger::LogLevel level)
        {
            if (level == Logger::LogLevel::Error)
            {
                errors.emplace_back(line);
            }
        };

        const auto report = LoadGamePlugins(
            ProjectWithBuild({{"plugins", nlohmann::json::array({"game-plugin-nowhere", "listed-linked"})}}),
            {.linked = linked});
        const std::size_t afterTheList = errors.size();
        const auto none = LoadGamePlugins(IO::ProjectFile{}, {.linked = linked});
        const std::size_t afterNone = errors.size();
        const auto bad = LoadGamePlugins(ProjectWithBuild({{"plugins", "listed-linked"}}), {.linked = linked});
        Logger::logEvent -= subscription;

        EXPECT_EQ(report.loaded, (std::vector<std::string>{"listed-linked"}));
        ASSERT_EQ(report.failed.size(), 1u);
        const auto mentions = [&errors](const std::string_view text)
        {
            return std::ranges::any_of(errors, [text](const std::string &line)
                                       { return line.find(text) != std::string::npos; });
        };
        EXPECT_TRUE(mentions("game-plugin-nowhere"));
        EXPECT_TRUE(mentions(report.failed[0].reason));
        EXPECT_TRUE(none.loaded.empty());
        EXPECT_TRUE(none.failed.empty());
        EXPECT_EQ(afterNone, afterTheList) << "a project that lists none logs nothing";
        EXPECT_TRUE(bad.loaded.empty());
        EXPECT_TRUE(mentions("build.plugins: not an array"));
    }

    TEST(ProjectPluginsTest, AProjectFoldersPluginForOtherSystemsIsNoError)
    {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "n2-project-plugins-platforms";
        std::error_code error;
        fs::remove_all(root, error);
        const std::string here = Plugins::PluginSettingsTarget(IO::ProjectFile{});
        const auto manifest = [&root](const std::string &name, const std::string_view text)
        {
            fs::create_directories(root / "plugins" / name);
            std::ofstream(root / "plugins" / name / "n2plugin.json", std::ios::binary) << text;
        };
        manifest("for-others", R"({"platforms": ["handheld", "console"]})");
        manifest("for-none", R"({"platforms": []})");
        manifest("for-here", R"({"platforms": ["handheld", ")" + here + R"("]})");
        manifest("says-nothing", "{}");
        manifest("broken", "{");
        manifest("odd", R"({"platforms": "handheld"})");

        std::vector<std::string> errors;
        std::vector<std::string> infos;
        const auto subscription = Logger::logEvent += [&](const std::string_view line, const Logger::LogLevel level)
        {
            if (level != Logger::LogLevel::Warn)
            {
                (level == Logger::LogLevel::Error ? errors : infos).emplace_back(line);
            }
        };
        const auto report = LoadGamePlugins(
            ProjectWithBuild({{"plugins", nlohmann::json::array({"for-others", "for-none", "for-here", "says-nothing",
                                                                  "broken", "odd", "no-folder"})}}),
            {.projectDirectory = root});
        Logger::logEvent -= subscription;
        fs::remove_all(root, error);

        ASSERT_EQ(report.notForThisPlatform.size(), 2u);
        EXPECT_EQ(report.notForThisPlatform[0].name, "for-others");
        EXPECT_EQ(report.notForThisPlatform[0].reason, "the plugin is for handheld, console, not for " + here);
        EXPECT_EQ(report.notForThisPlatform[1].reason, "the plugin is for no target, not for " + here);
        // Each of the others should be here and has no library
        EXPECT_EQ(report.failed.size(), 5u);
        EXPECT_EQ(errors.size(), 5u);
        const auto mentions = [](const std::vector<std::string> &lines, const std::string_view text)
        {
            return std::ranges::any_of(lines, [text](const std::string &line)
                                       { return line.find(text) != std::string::npos; });
        };
        EXPECT_TRUE(mentions(infos, "'for-others' is left out"));
        EXPECT_FALSE(mentions(errors, "for-others"));
        EXPECT_TRUE(mentions(errors, "'for-here' is not loaded"));
    }

#ifdef N2_SAMPLE_PLUGIN_PATH
    TEST(ProjectPluginsTest, ALibraryIsLoadedFromTheProjectsPluginFolder)
    {
        // The sample's library calls itself n2sample_shared (tests/engine/CMakeLists.txt)
        const std::string name = "n2sample_shared";
        const auto project = std::filesystem::temp_directory_path() / "n2-project-plugins-test";
        const auto folder = project / "plugins" / name / "bin" / Plugins::PluginPlatformFolder();
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        ASSERT_FALSE(error) << error.message();
        // On Windows an earlier run in this process may hold the copy: it is then the file wanted
        std::filesystem::copy_file(N2_SAMPLE_PLUGIN_PATH, folder / Plugins::PluginLibraryFileName(name),
                                   std::filesystem::copy_options::skip_existing, error);
        ASSERT_FALSE(error) << error.message();

        const std::vector<std::string> names = {name};
        const auto report = LoadProjectPlugins(names, {.projectDirectory = project});
        EXPECT_EQ(report.loaded, names) << (report.failed.empty() ? "" : report.failed.front().reason);
        EXPECT_NE(PluginRegistry::Instance().Find(name), nullptr);
        std::filesystem::remove_all(project, error);
    }
#endif
}

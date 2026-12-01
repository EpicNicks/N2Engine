// A project's plugin list and where its plugins are loaded from (issue #480; docs/scripting-lua.html#native-plugins).
// A loaded plugin stays loaded, so each test uses names of its own.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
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

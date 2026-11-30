#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/HostPlugins.hpp>
#include <editor-server/Protocol.hpp>
#include <editor-server/Serialization.hpp>
#include <engine/io/ProjectFile.hpp>
#include <engine/plugins/PluginRegistry.hpp>
#include <engine/plugins/ProjectPlugins.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;
namespace fs = std::filesystem;

// The editor host's gate for native plugins (--allow-plugins, issue #480) and GetPlugins (protocol 1.37.0). The host's
// command line is in HostOptionsTests.cpp; the real host with and without the flag is tests/smoke/editor_host_smoke.py's
// plugins scenario. A loaded plugin stays loaded for the life of the process, so each test that loads one uses a name of
// its own, and a closed gate is shown by what it reports for a library that is there.

namespace
{
    constexpr uint8_t ErrorType = static_cast<uint8_t>(ResponseType::Error);
    constexpr uint8_t PluginsType = static_cast<uint8_t>(ResponseType::Plugins);

    /// A project folder under the temporary folder, removed at the end
    class TempProject
    {
    public:
        explicit TempProject(const std::string &name)
            : root(fs::temp_directory_path() / ("n2-host-plugins-" + name))
        {
            std::error_code error;
            fs::remove_all(root, error);
            fs::create_directories(root, error);
        }

        ~TempProject()
        {
            // A loaded library can't be removed on Windows: what is left is in the temporary folder
            std::error_code error;
            fs::remove_all(root, error);
        }

        TempProject(const TempProject &) = delete;
        TempProject &operator=(const TempProject &) = delete;

        [[nodiscard]] fs::path Library(const std::string &plugin) const
        {
            return root / "plugins" / plugin / "bin" / Plugins::PluginPlatformFolder() /
                   Plugins::PluginLibraryFileName(plugin);
        }

        /// A file where the plugin's library belongs that is no library
        void WriteNotALibrary(const std::string &plugin) const
        {
            fs::create_directories(Library(plugin).parent_path());
            std::ofstream(Library(plugin), std::ios::binary) << "this is not a library";
        }

        fs::path root;
    };

    IO::ProjectFile ProjectListing(json plugins)
    {
        IO::ProjectFile project;
        project.name = "Plugins";
        project.unknownKeys["build"] = json{{"plugins", std::move(plugins)}};
        return project;
    }

    const HostPluginMode AllowedPlay{.allowPlugins = true, .readOnly = false, .runsScripts = true};

    struct Response
    {
        uint8_t type = 0;
        std::vector<uint8_t> payload;

        [[nodiscard]] std::string Text() const { return {payload.begin(), payload.end()}; }
    };

    Response Execute(EditorServer &server, const CommandType command, const std::vector<uint8_t> &payload = {})
    {
        const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(command), payload);
        if (frame.size() < 5)
        {
            return {};
        }
        return {frame[0], {frame.begin() + 5, frame.end()}};
    }

    /// GetPlugins's PluginsInfo: the one json field of the response
    json Info(EditorServer &server)
    {
        const Response response = Execute(server, CommandType::GetPlugins);
        EXPECT_EQ(response.type, PluginsType) << response.Text();
        if (response.type != PluginsType || response.payload.size() < 4)
        {
            return json::object();
        }
        return json::parse(std::string(response.payload.begin() + 4, response.payload.end()));
    }
}

// ==================== The gate ====================

TEST(HostPluginGateTest, OnlyAnAllowedWritableHostThatRunsScriptsIsOpen)
{
    for (const bool allow : {false, true})
    {
        for (const bool readOnly : {false, true})
        {
            for (const bool runsScripts : {false, true})
            {
                const HostPluginGate gate =
                    DecideHostPluginGate({.allowPlugins = allow, .readOnly = readOnly, .runsScripts = runsScripts});
                const HostPluginGate expected = readOnly      ? HostPluginGate::ReadOnly
                                                : !allow      ? HostPluginGate::NotAllowed
                                                : runsScripts ? HostPluginGate::Open
                                                              : HostPluginGate::NoScripts;
                EXPECT_EQ(gate, expected) << allow << readOnly << runsScripts;
            }
        }
    }
    // The defaults are closed
    EXPECT_EQ(DecideHostPluginGate({}), HostPluginGate::NotAllowed);
}

TEST(HostPluginGateTest, EveryClosedGateSaysWhyAndTheNamesAreTheSpecs)
{
    EXPECT_EQ(HostPluginGateName(HostPluginGate::Open), "open");
    EXPECT_EQ(HostPluginGateName(HostPluginGate::ReadOnly), "readOnly");
    EXPECT_EQ(HostPluginGateName(HostPluginGate::NotAllowed), "notAllowed");
    EXPECT_EQ(HostPluginGateName(HostPluginGate::NoScripts), "noScripts");
    EXPECT_TRUE(HostPluginGateReason(HostPluginGate::Open).empty());
    EXPECT_NE(HostPluginGateReason(HostPluginGate::ReadOnly).find("--read-only"), std::string_view::npos);
    EXPECT_NE(HostPluginGateReason(HostPluginGate::NotAllowed).find("--allow-plugins"), std::string_view::npos);
    EXPECT_NE(HostPluginGateReason(HostPluginGate::NoScripts).find("runs no scripts"), std::string_view::npos);
}

TEST(HostPluginsTest, AClosedGateTouchesNoLibraryAndSaysWhyEachIsLeftOut)
{
    const TempProject project("closed");
    project.WriteNotALibrary("closed-gate");
    const IO::ProjectFile file = ProjectListing(json::array({"closed-gate", "closed-missing"}));

    struct Closed
    {
        HostPluginMode mode;
        HostPluginGate gate;
    };
    const std::vector<Closed> closed = {
        {{.allowPlugins = false, .runsScripts = true}, HostPluginGate::NotAllowed},
        {{.allowPlugins = false}, HostPluginGate::NotAllowed},
        {{.allowPlugins = true, .readOnly = true, .runsScripts = true}, HostPluginGate::ReadOnly},
        {{.allowPlugins = true}, HostPluginGate::NoScripts},
    };
    for (const auto &[mode, gate] : closed)
    {
        const HostPlugins result = LoadHostPlugins(file, project.root, mode);
        EXPECT_EQ(result.gate, gate);
        EXPECT_EQ(result.allowed, mode.allowPlugins);
        EXPECT_TRUE(result.listError.empty()) << result.listError;
        ASSERT_EQ(result.plugins.size(), 2u);
        EXPECT_EQ(result.plugins[0].name, "closed-gate");
        EXPECT_EQ(result.plugins[1].name, "closed-missing");
        for (const HostPlugin &plugin : result.plugins)
        {
            EXPECT_FALSE(plugin.loaded);
            EXPECT_EQ(plugin.reason, HostPluginGateReason(gate));
            EXPECT_TRUE(plugin.detail.empty()) << "nothing was tried: " << plugin.detail;
        }
    }
}

TEST(HostPluginsTest, ABadListLoadsNothingAndNamesTheKey)
{
    const TempProject project("bad-list");
    const HostPlugins result =
        LoadHostPlugins(ProjectListing(json::array({"../escape"})), project.root, AllowedPlay);
    EXPECT_TRUE(result.plugins.empty());
    EXPECT_NE(result.listError.find("build.plugins"), std::string::npos) << result.listError;
    const json info = HostPluginsInfo(result, false);
    EXPECT_EQ(info.at("listError").get<std::string>(), result.listError);
    EXPECT_TRUE(info.at("plugins").empty());
}

TEST(HostPluginsTest, AProjectThatListsNoneHasNone)
{
    const TempProject project("none");
    const HostPlugins result = LoadHostPlugins(IO::ProjectFile{}, project.root, AllowedPlay);
    EXPECT_EQ(result.gate, HostPluginGate::Open);
    EXPECT_TRUE(result.plugins.empty());
    EXPECT_TRUE(result.listError.empty());
    EXPECT_FALSE(HostPluginsInfo(result, true).contains("listError"));
}

TEST(HostPluginsTest, OnlyALocalClientIsToldTheLoadersMessage)
{
    if (!Plugins::PluginRegistry::LoadsLibraries() || Plugins::PluginPlatformFolder().empty())
    {
        GTEST_SKIP() << "this platform loads no plugin libraries";
    }
    const TempProject project("reasons");
    project.WriteNotALibrary("not-a-library");
    const HostPlugins result = LoadHostPlugins(ProjectListing(json::array({"not-a-library", "absent"})), project.root,
                                               AllowedPlay);
    ASSERT_EQ(result.plugins.size(), 2u);
    for (const HostPlugin &plugin : result.plugins)
    {
        EXPECT_FALSE(plugin.loaded);
        EXPECT_FALSE(plugin.detail.empty());
    }

    const std::string folder = "n2-host-plugins-reasons";
    const json remote = HostPluginsInfo(result, false);
    EXPECT_EQ(remote.dump().find(folder), std::string::npos) << remote.dump();
    EXPECT_NE(remote.at("plugins")[0].at("reason").get<std::string>().find("host's log"), std::string::npos);
    const std::string missing = remote.at("plugins")[1].at("reason").get<std::string>();
    EXPECT_EQ(missing, "no library plugins/absent/bin/" + std::string(Plugins::PluginPlatformFolder()) + "/" +
                           Plugins::PluginLibraryFileName("absent") + " in the project");

    const json local = HostPluginsInfo(result, true);
    EXPECT_NE(local.at("plugins")[0].at("reason").get<std::string>().find(folder), std::string::npos) << local.dump();
    EXPECT_EQ(local.at("gate").get<std::string>(), "open");
    EXPECT_EQ(local.at("reason").get<std::string>(), "");
    EXPECT_TRUE(local.at("allowed").get<bool>());
}

#ifdef N2_SAMPLE_PLUGIN_PATH
TEST(HostPluginsTest, AnOpenGateLoadsFromTheProjectsPluginFolderAndTheRestAreReported)
{
    // The sample's library calls itself n2sample_shared (tests/engine/CMakeLists.txt)
    const std::string name = "n2sample_shared";
    const TempProject project("open");
    std::error_code error;
    fs::create_directories(project.Library(name).parent_path(), error);
    ASSERT_FALSE(error) << error.message();
    fs::copy_file(N2_SAMPLE_PLUGIN_PATH, project.Library(name), fs::copy_options::skip_existing, error);
    ASSERT_FALSE(error) << error.message();
    const IO::ProjectFile file = ProjectListing(json::array({"open-missing", name}));

    // Closed gates first: the library is there and stays unloaded (unless a run before this one in the process loaded it)
    const bool loadedBefore = Plugins::PluginRegistry::Instance().Find(name) != nullptr;
    for (const HostPluginMode &mode : {HostPluginMode{.runsScripts = true}, HostPluginMode{.allowPlugins = true},
                                       HostPluginMode{.allowPlugins = true, .readOnly = true, .runsScripts = true}})
    {
        const HostPlugins closed = LoadHostPlugins(file, project.root, mode);
        ASSERT_EQ(closed.plugins.size(), 2u);
        EXPECT_FALSE(closed.plugins[1].loaded);
        EXPECT_EQ(Plugins::PluginRegistry::Instance().Find(name) != nullptr, loadedBefore);
    }

    const HostPlugins open = LoadHostPlugins(file, project.root, AllowedPlay);
    ASSERT_EQ(open.plugins.size(), 2u);
    EXPECT_FALSE(open.plugins[0].loaded);
    EXPECT_TRUE(open.plugins[1].loaded) << open.plugins[1].detail;
    EXPECT_EQ(open.plugins[1].version, "1.0");
    EXPECT_NE(Plugins::PluginRegistry::Instance().Find(name), nullptr);

    const json info = HostPluginsInfo(open, false);
    EXPECT_EQ(info.at("plugins")[1], (json{{"name", name}, {"loaded", true}, {"version", "1.0"}}));
}
#endif

// ==================== GetPlugins ====================

TEST(GetPluginsTest, WithoutAProjectItIsAnError)
{
    EditorServer server;
    const Response response = Execute(server, CommandType::GetPlugins);
    EXPECT_EQ(response.type, ErrorType);
    EXPECT_NE(response.Text().find("No project"), std::string::npos) << response.Text();
}

TEST(GetPluginsTest, AServerGivenNoReportListsTheProjectsPluginsWithAClosedGate)
{
    for (const bool readOnly : {false, true})
    {
        const TempProject project("server-default");
        EditorServer server;
        ASSERT_TRUE(server.SetReadOnly(readOnly));
        server.SetProject(project.root, ProjectListing(json::array({"a", "b"})));

        const json info = Info(server);
        EXPECT_EQ(info.at("gate").get<std::string>(), readOnly ? "readOnly" : "notAllowed");
        EXPECT_FALSE(info.at("allowed").get<bool>());
        ASSERT_EQ(info.at("plugins").size(), 2u);
        EXPECT_FALSE(info.at("plugins")[0].at("loaded").get<bool>());
        EXPECT_EQ(info.at("plugins")[1].at("name").get<std::string>(), "b");
    }
}

TEST(GetPluginsTest, TheReportIsAnsweredAndARemoteClientIsToldNoHostText)
{
    const TempProject project("server-report");
    EditorServer server;
    server.SetProject(project.root, ProjectListing(json::array({"broken"})));
    HostPlugins report;
    report.allowed = true;
    report.gate = HostPluginGate::Open;
    report.plugins.push_back({.name = "broken", .reason = "public words", .detail = "C:/secret/broken.dll is broken"});
    server.SetPlugins(report);

    const json local = Info(server);
    EXPECT_EQ(local.at("plugins")[0].at("reason").get<std::string>(), "C:/secret/broken.dll is broken");

    server.SetCallerRemote(true);
    const json remote = Info(server);
    EXPECT_EQ(remote.at("plugins")[0].at("reason").get<std::string>(), "public words");
    EXPECT_EQ(remote.dump().find("secret"), std::string::npos) << remote.dump();
}

// The host's command line alone opens the gate: GetPlugins is a read, and the commands that write the project file leave
// both build.plugins and the gate alone
TEST(GetPluginsTest, NoCommandTurnsLoadingOn)
{
    EXPECT_TRUE(EditorServer::IsReadCommand(static_cast<uint8_t>(CommandType::GetPlugins)));
    EXPECT_FALSE(EditorServer::IsEditOnlyCommand(static_cast<uint8_t>(CommandType::GetPlugins)));
    EXPECT_EQ(EditorServer::NestedCommandPolicy(static_cast<uint8_t>(CommandType::GetPlugins)), false);
    EXPECT_TRUE(EditorServer::RoleAllows(TokenRole::Viewer, static_cast<uint8_t>(CommandType::GetPlugins)));

    const TempProject project("no-command");
    const auto created = IO::CreateProject(project.root / "game");
    ASSERT_TRUE(created) << created.error().message;
    EditorServer server;
    server.SetProject(project.root / "game", *created);

    BufferWriter build;
    build.WriteString(json{{"plugins", json::array({"sneaked"})}}.dump());
    EXPECT_EQ(Execute(server, CommandType::SetBuildSettings, build.Release()).type, ErrorType);

    const json info = Info(server);
    EXPECT_EQ(info.at("gate").get<std::string>(), "notAllowed");
    EXPECT_TRUE(info.at("plugins").empty());
}

TEST(GetPluginsTest, HelloListsTheCapability)
{
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "plugins"), capabilities.end());
}

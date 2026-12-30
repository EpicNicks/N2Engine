#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/HostPluginStore.hpp>
#include <editor-server/Protocol.hpp>
#include <editor-server/Serialization.hpp>
#include <engine/io/ProjectFile.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

// Changing the native plugins of a remote host's project (--allow-plugin-changes, issue #614, protocol 1.53.0): the request,
// what a client is told, the runner and the two commands. n2build's own part is tools/n2build/plugin-store.test.mjs. The tests
// that run a child use a shell script in the place of n2build, so they are POSIX only.

namespace
{
    class TempFolder
    {
    public:
        explicit TempFolder(const std::string &name) : root(fs::temp_directory_path() / ("n2-plugin-store-" + name))
        {
            std::error_code error;
            fs::remove_all(root, error);
            fs::create_directories(root, error);
        }

        ~TempFolder()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        TempFolder(const TempFolder &) = delete;
        TempFolder &operator=(const TempFolder &) = delete;

        fs::path root;
    };

    json Info(EditorServer &server, const CommandType command, const std::vector<uint8_t> &payload = {})
    {
        const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(command), payload);
        if (frame.size() < 9 || frame[0] != static_cast<uint8_t>(ResponseType::PluginStore))
        {
            ADD_FAILURE() << "not a PluginStore answer";
            return json::object();
        }
        return json::parse(std::string(frame.begin() + 9, frame.end()));
    }

    json Ask(EditorServer &server, const std::string &action, const std::string &name = "", const std::string &version = "")
    {
        BufferWriter writer;
        writer.WriteString(action);
        writer.WriteString(name);
        writer.WriteString(version);
        return Info(server, CommandType::PluginStoreStart, writer.Release());
    }

    std::string ReadFile(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }
}

TEST(PluginStoreRequestTest, OnlyANameAndAVersionPass)
{
    const auto refused = [](const std::string &action, const std::string &name, const std::string &version)
    { return !HostPluginStore::Validate({action, name, version}).empty(); };
    EXPECT_FALSE(refused("installed", "", ""));
    EXPECT_FALSE(refused("available", "", ""));
    EXPECT_FALSE(refused("preview", "admob", ""));
    EXPECT_FALSE(refused("preview", "admob", "1.2.0"));
    EXPECT_FALSE(refused("add", "steam_works-2", "1.2.0-rc.1+b"));
    EXPECT_FALSE(refused("remove", "admob", ""));

    EXPECT_TRUE(refused("build", "admob", ""));
    EXPECT_TRUE(refused("", "", ""));
    EXPECT_TRUE(refused("installed", "admob", ""));
    EXPECT_TRUE(refused("add", "admob", "")) << "an add names the version that was shown";
    EXPECT_TRUE(refused("remove", "admob", "1.0"));
    for (const std::string name : {"", "https://host.example/x.git", "git@host.example:x", "../x", "a b", "--force", "-x", "a\nb"})
    {
        EXPECT_TRUE(refused("preview", name, "")) << name;
    }
    EXPECT_TRUE(refused("preview", std::string(65, 'a'), ""));
    for (const std::string version : {"--force", "-1", "1 0", "a/b", "1;2", "1\n", ".1"})
    {
        EXPECT_TRUE(refused("add", "admob", version)) << version;
    }
}

TEST(PluginStoreRequestTest, AClientIsToldNoPathAndNoPrivateAddress)
{
    const auto shown = [](const std::string &text) { return HostPluginStore::ForClient(text, "/home/me/my game"); };
    EXPECT_EQ(shown("plugins/admob 1.0 and/or 2.0: fine"), "plugins/admob 1.0 and/or 2.0: fine");
    EXPECT_EQ(shown("/home/me/my game/plugins/x"), "<project>/plugins/x");
    EXPECT_EQ(shown("from https://github.com/a/b.git, not"), "from https://github.com/a/b.git, not");
    EXPECT_EQ(shown("from https://me:pw@host/a.git, not"), "from another repository, not");
    EXPECT_EQ(shown("'file:///srv/plugins' and git@host:x and ssh://me@host/x"),
              "'another repository' and another repository and another repository");
    EXPECT_EQ(shown("open '/tmp/n2build-x/a': C:\\Users\\me D:/x"),
              "open 'a path of the host': a path of the host a path of the host");
}

TEST(PluginStoreRequestTest, AChangeTouchesOneNameOfThePluginsAndNothingElse)
{
    const json before = json::parse(R"({"build": {"plugins": ["a", "b"], "strictFp": true}, "other": 1})");
    const auto added = HostPluginStore::WithPlugin(before, {"c", false});
    ASSERT_TRUE(added);
    EXPECT_EQ(*added, json::parse(R"({"build": {"plugins": ["a", "b", "c"], "strictFp": true}, "other": 1})"));
    const auto removed = HostPluginStore::WithPlugin(before, {"a", true});
    ASSERT_TRUE(removed);
    EXPECT_EQ(*removed, json::parse(R"({"build": {"plugins": ["b"], "strictFp": true}, "other": 1})"));
    EXPECT_FALSE(HostPluginStore::WithPlugin(before, {"a", false}));
    EXPECT_FALSE(HostPluginStore::WithPlugin(before, {"c", true}));
    EXPECT_FALSE(HostPluginStore::WithPlugin(json::object(), {"c", true}));
    const auto first = HostPluginStore::WithPlugin(json::object(), {"c", false});
    ASSERT_TRUE(first);
    EXPECT_EQ(*first, json::parse(R"({"build": {"plugins": ["c"]}})"));
}

TEST(PluginStoreCommandsTest, AreAdminOnlyAndNotForAPlayHostOrAnExtension)
{
    for (const CommandType command : {CommandType::PluginStoreStart, CommandType::GetPluginStore})
    {
        const auto id = static_cast<uint8_t>(command);
        EXPECT_FALSE(EditorServer::IsReadCommand(id));
        EXPECT_TRUE(EditorServer::IsEditOnlyCommand(id));
        EXPECT_TRUE(EditorServer::IsBuildCommand(id)) << "--build-owner covers it";
        EXPECT_EQ(EditorServer::NestedCommandPolicy(id), false);
        EXPECT_TRUE(EditorServer::RoleAllows(TokenRole::Admin, id));
        EXPECT_FALSE(EditorServer::RoleAllows(TokenRole::Editor, id));
        EXPECT_FALSE(EditorServer::RoleAllows(TokenRole::Viewer, id));
    }
    EXPECT_FALSE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::PluginStoreStart))) << "audited";
    EXPECT_TRUE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::GetPluginStore)));
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "pluginStore"), capabilities.end());
}

TEST(PluginStoreCommandsTest, AHostThatMayBuildAndLoadStillChangesNoPlugins)
{
    const TempFolder folder("closed");
    const auto created = IO::CreateProject(folder.root / "game");
    ASSERT_TRUE(created);
    EditorServer server;
    server.SetProject(folder.root / "game", *created);
    BuildTooling tooling;
    tooling.node = "node";
    tooling.script = "n2build.mjs";
    server.SetBuild(true, tooling, true);

    for (const json &info : {Info(server, CommandType::GetPluginStore), Ask(server, "add", "admob", "1.0"), Ask(server, "cancel")})
    {
        EXPECT_FALSE(info.at("ok").get<bool>());
        EXPECT_EQ(info.at("gate").get<std::string>(), "notAllowed");
        EXPECT_NE(info.at("reason").get<std::string>().find("--allow-plugin-changes"), std::string::npos);
        EXPECT_TRUE(info.at("loads").get<bool>());
        EXPECT_TRUE(info.at("builds").get<bool>());
        EXPECT_FALSE(info.contains("state"));
    }
}

TEST(PluginStoreCommandsTest, AllowingPluginChangesOpensNeitherBuildingNorLoading)
{
    const TempFolder folder("only");
    const auto created = IO::CreateProject(folder.root / "game");
    ASSERT_TRUE(created);
    EditorServer server;
    server.SetProject(folder.root / "game", *created);
    BuildTooling tooling;
    tooling.unavailable = "Node.js was not found";
    server.SetPluginChanges(true, tooling);

    const json info = Info(server, CommandType::GetPluginStore);
    EXPECT_EQ(info.at("gate").get<std::string>(), "noTooling");
    EXPECT_EQ(info.at("detail").get<std::string>(), "Node.js was not found");
    EXPECT_FALSE(info.at("loads").get<bool>());
    EXPECT_FALSE(info.at("builds").get<bool>());

    const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(CommandType::BuildList), {});
    ASSERT_GT(frame.size(), 9u);
    EXPECT_EQ(json::parse(std::string(frame.begin() + 9, frame.end())).at("gate").get<std::string>(), "notAllowed");
}

#ifndef _WIN32

namespace
{
    constexpr const char *Commit = "0123456789abcdef0123456789abcdef01234567";

    /// Stands in for n2build: writes its arguments to <folder>/calls, one run a line. While <folder>/hold exists it waits
    std::string FakeN2build(const fs::path &folder)
    {
        return "echo \"$*\" >> '" + folder.string() + "/calls'\n"
               "while [ -e '" + folder.string() + "/hold' ]; do sleep 0.05; done\n"
               "case \"$3\" in\n"
               "  refused) echo '{\"type\":\"result\",\"ok\":false,\"error\":\"from file:///srv/secret, not\"}'; exit 1 ;;\n"
               "  silent) exit 3 ;;\n"
               "esac\n"
               "echo 'some line'\n"
               "echo '{\"type\":\"result\",\"ok\":true,\"plugin\":\"admob\",\"version\":\"1.2.0\",\"folder\":\"plugins/admob\","
               "\"commit\":\"" + std::string(Commit) + "\",\"source\":\"file:///srv/secret\"}'\n";
    }
}

class PluginStoreOnAHostTest : public ::testing::Test
{
protected:
    PluginStoreOnAHostTest() : folder("host")
    {
        const auto created = IO::CreateProject(folder.root / "game");
        EXPECT_TRUE(created);
        script = folder.root / "fake-n2build.sh";
        std::ofstream(script) << FakeN2build(folder.root);
        tooling.node = "/bin/sh";
        tooling.script = script;
        server = std::make_unique<EditorServer>();
        server->SetProject(folder.root / "game", *created);
        server->SetPluginChanges(true, tooling);
    }

    json Finished()
    {
        for (int i = 0; i < 750; ++i)
        {
            json info = Info(*server, CommandType::GetPluginStore);
            if (info.at("state").at("status").get<std::string>() != "running")
            {
                return info.at("state");
            }
            std::this_thread::sleep_for(20ms);
        }
        ADD_FAILURE() << "the run did not end";
        return json::object();
    }

    [[nodiscard]] std::string Calls() const { return ReadFile(folder.root / "calls"); }
    [[nodiscard]] json Listed() const
    {
        const json project = json::parse(ReadFile(folder.root / "game" / "project.n2proj"));
        return project.value("build", json::object()).value("plugins", json::array());
    }
    void Hold() const { std::ofstream(folder.root / "hold") << "x"; }
    void Release() const { fs::remove(folder.root / "hold"); }

    TempFolder folder;
    fs::path script;
    BuildTooling tooling;
    std::unique_ptr<EditorServer> server;
};

TEST_F(PluginStoreOnAHostTest, AnAddTakesTheCommitAndFolderOfThePreviewAndListsThePlugin)
{
    EXPECT_FALSE(Ask(*server, "add", "admob", "1.2.0").at("ok").get<bool>()) << "nothing was shown yet";
    EXPECT_TRUE(Calls().empty());

    ASSERT_TRUE(Ask(*server, "preview", "admob").at("ok").get<bool>());
    const json preview = Finished();
    EXPECT_EQ(preview.at("status").get<std::string>(), "succeeded");
    EXPECT_EQ(preview.at("result").at("commit").get<std::string>(), Commit);
    EXPECT_EQ(preview.at("result").at("source").get<std::string>(), "another repository");
    EXPECT_TRUE(Listed().empty()) << "a preview changes nothing";

    EXPECT_FALSE(Ask(*server, "add", "admob", "1.3.0").at("ok").get<bool>()) << "not the version that was shown";
    EXPECT_FALSE(Ask(*server, "add", "other", "1.2.0").at("ok").get<bool>());
    ASSERT_TRUE(Ask(*server, "add", "admob", "1.2.0").at("ok").get<bool>());
    EXPECT_EQ(Finished().at("status").get<std::string>(), "succeeded");
    EXPECT_EQ(Listed(), json::array({"admob"}));

    const std::string game = (folder.root / "game").string();
    EXPECT_EQ(Calls(), "plugins add admob --project " + game + " --json --same-source --dry-run\n"
                       "plugins add admob --project " + game + " --json --keep-project-file --same-source --version 1.2.0"
                       " --expect-commit=" + Commit + " --expect-folder=plugins/admob\n");

    EXPECT_FALSE(Ask(*server, "add", "admob", "1.2.0").at("ok").get<bool>()) << "a preview is good for one add";

    ASSERT_TRUE(Ask(*server, "remove", "admob").at("ok").get<bool>());
    EXPECT_EQ(Finished().at("status").get<std::string>(), "succeeded");
    EXPECT_TRUE(Listed().empty());
    EXPECT_EQ(Calls().find("--force"), std::string::npos);
}

TEST_F(PluginStoreOnAHostTest, AFailedRunSaysWhyWithoutTheHostsAddressesAndListsNothing)
{
    ASSERT_TRUE(Ask(*server, "remove", "refused").at("ok").get<bool>());
    json state = Finished();
    EXPECT_EQ(state.at("status").get<std::string>(), "failed");
    EXPECT_EQ(state.at("error").get<std::string>(), "from another repository, not");
    ASSERT_TRUE(Ask(*server, "remove", "silent").at("ok").get<bool>());
    state = Finished();
    EXPECT_EQ(state.at("status").get<std::string>(), "failed");
    EXPECT_NE(state.at("error").get<std::string>().find("code 3"), std::string::npos);
    EXPECT_TRUE(Listed().empty());
}

TEST_F(PluginStoreOnAHostTest, OneRunAtATimeAndCancelEndsIt)
{
    Hold();
    ASSERT_TRUE(Ask(*server, "available").at("ok").get<bool>());
    EXPECT_FALSE(Ask(*server, "installed").at("ok").get<bool>());
    const json cancelled = Ask(*server, "cancel");
    EXPECT_TRUE(cancelled.at("ok").get<bool>());
    EXPECT_EQ(Finished().at("status").get<std::string>(), "cancelled");
    Release();
    EXPECT_TRUE(Ask(*server, "installed").at("ok").get<bool>());
    EXPECT_EQ(Finished().at("status").get<std::string>(), "succeeded");
}

TEST_F(PluginStoreOnAHostTest, NoChangeBesideABuildAndNoBuildBesideAChange)
{
    server->SetBuild(true, tooling, false);
    const auto build = [this]
    {
        BufferWriter writer;
        writer.WriteString("linux");
        writer.WriteString("");
        const std::vector<uint8_t> frame = server->ExecuteCommand(static_cast<uint8_t>(CommandType::BuildStart), writer.Release());
        return json::parse(std::string(frame.begin() + 9, frame.end()));
    };
    Hold();
    ASSERT_TRUE(Ask(*server, "remove", "admob").at("ok").get<bool>());
    const json refused = build();
    EXPECT_FALSE(refused.at("ok").get<bool>());
    EXPECT_NE(refused.at("error").get<std::string>().find("plugins"), std::string::npos);
    Release();
    EXPECT_EQ(Finished().at("status").get<std::string>(), "succeeded");

    Hold();
    ASSERT_TRUE(build().at("ok").get<bool>());
    EXPECT_FALSE(Ask(*server, "remove", "admob").at("ok").get<bool>());
    EXPECT_TRUE(Ask(*server, "installed").at("ok").get<bool>()) << "looking is fine";
    Release();
    EXPECT_EQ(Finished().at("status").get<std::string>(), "succeeded");
}

TEST_F(PluginStoreOnAHostTest, AChangeNobodyAskedAboutIsTakenByTheMainLoopAndByTheHostsEnd)
{
    ASSERT_TRUE(Ask(*server, "preview", "admob").at("ok").get<bool>());
    (void)Finished();
    ASSERT_TRUE(Ask(*server, "add", "admob", "1.2.0").at("ok").get<bool>());
    for (int i = 0; i < 750 && Listed().empty(); ++i)
    {
        (void)server->ProcessCommands(); // no client polls: the session may be gone
        std::this_thread::sleep_for(20ms);
    }
    EXPECT_EQ(Listed(), json::array({"admob"}));

    ASSERT_TRUE(Ask(*server, "remove", "admob").at("ok").get<bool>());
    server.reset();
    EXPECT_TRUE(Listed().empty());
}

TEST_F(PluginStoreOnAHostTest, APreviewIsForTheUserWhoSawIt)
{
    HostPluginStore store({.program = "/bin/sh", .prefix = {script.string()}, .projectRoot = folder.root / "game"});
    const auto wait = [&store]
    {
        for (int i = 0; i < 750 && store.State().at("status") == "running"; ++i)
        {
            std::this_thread::sleep_for(20ms);
        }
    };
    ASSERT_EQ(store.Start({"preview", "admob", ""}, "alice"), "");
    wait();
    EXPECT_NE(store.Start({"add", "admob", "1.2.0"}, "bob"), "");
    EXPECT_EQ(store.Start({"add", "admob", "1.2.0"}, "alice"), "");
    wait();
    const auto changes = store.TakeChanges();
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].name, "admob");
    EXPECT_FALSE(changes[0].removed);
    EXPECT_TRUE(store.TakeChanges().empty());
}

#endif

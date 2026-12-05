#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <signal.h>
#include <sys/types.h>
#endif

#include <nlohmann/json.hpp>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/HostBuild.hpp>
#include <editor-server/Protocol.hpp>
#include <editor-server/Serialization.hpp>
#include <engine/io/ProjectFile.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

// The editor host's builds (--allow-builds, issue #520, protocol 1.38.0): the gate, the request n2build is given, the
// bounded log, the process tree that ends together, the runner, and the five commands. The host's command line is in
// HostOptionsTests.cpp. The tests that run a child use /bin/sh on POSIX (a script that stands in for n2build); on Windows
// the process tree is tested with cmd.exe and the runner and the commands are not.

namespace
{
    constexpr uint8_t ErrorType = static_cast<uint8_t>(ResponseType::Error);
    constexpr uint8_t BuildType = static_cast<uint8_t>(ResponseType::Build);

    /// A folder under the temporary folder, removed at the end
    class TempFolder
    {
    public:
        explicit TempFolder(const std::string &name) : root(fs::temp_directory_path() / ("n2-host-build-" + name))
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

    /// Waits for `done` for up to `limit`
    template <typename Predicate>
    bool WaitFor(Predicate done, const std::chrono::milliseconds limit = 15000ms)
    {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < end)
        {
            if (done())
            {
                return true;
            }
            std::this_thread::sleep_for(20ms);
        }
        return done();
    }

    /// Everything a process tree wrote, until it was gone or `limit` passed
    std::string ReadAll(ProcessTree &process, const std::chrono::milliseconds limit = 15000ms)
    {
        std::string output;
        const auto end = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < end)
        {
            if (!process.Read(output, 100ms))
            {
                break;
            }
        }
        return output;
    }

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

    /// The BuildInfo of a build command's answer
    json Info(EditorServer &server, const CommandType command, const std::vector<uint8_t> &payload = {})
    {
        const Response response = Execute(server, command, payload);
        EXPECT_EQ(response.type, BuildType) << response.Text();
        if (response.type != BuildType || response.payload.size() < 4)
        {
            return json::object();
        }
        return json::parse(std::string(response.payload.begin() + 4, response.payload.end()));
    }

    std::vector<uint8_t> StartPayload(const std::string &target, const std::string &config = "")
    {
        BufferWriter writer;
        writer.WriteString(target);
        writer.WriteString(config);
        return writer.Release();
    }

    std::vector<uint8_t> StatePayload(const uint32_t afterSeq)
    {
        BufferWriter writer;
        writer.WriteU32(afterSeq);
        return writer.Release();
    }

    std::vector<uint8_t> StartPayloadWithArchive(const std::string &target, const std::string &archive)
    {
        BufferWriter writer;
        writer.WriteString(target);
        writer.WriteString("");
        writer.WriteString(archive);
        return writer.Release();
    }

    std::vector<uint8_t> ArtifactPayload(const uint32_t buildId, const uint32_t offset, const uint32_t maxBytes)
    {
        BufferWriter writer;
        writer.WriteU32(buildId);
        writer.WriteU32(offset);
        writer.WriteU32(maxBytes);
        return writer.Release();
    }

    /// A BuildArtifact answer: the info object, then the chunk's bytes
    struct Artifact
    {
        json info;
        std::string data;
    };

    Artifact DecodeArtifact(const Response &response)
    {
        Artifact answer;
        if (response.payload.size() < 4)
        {
            return answer;
        }
        uint32_t length = 0;
        for (int i = 0; i < 4; ++i)
        {
            length |= static_cast<uint32_t>(response.payload[static_cast<std::size_t>(i)]) << (8 * i);
        }
        if (response.payload.size() < 4u + length)
        {
            return answer;
        }
        answer.info = json::parse(std::string(response.payload.begin() + 4, response.payload.begin() + 4 + length));
        answer.data.assign(response.payload.begin() + 4 + length, response.payload.end());
        return answer;
    }

#ifndef _WIN32
    /// A runner whose "n2build" is `sh -c <script> n2build <n2build's arguments>`: $1 is the n2build command
    HostBuildRunner::Config ShellConfig(const std::string &script, const fs::path &projectRoot = "/proj",
                                        const bool allowPlugins = false)
    {
        return {.program = "/bin/sh", .prefix = {"-c", script, "n2build"}, .projectRoot = projectRoot,
                .allowPlugins = allowPlugins};
    }

    bool WaitUntilDone(const HostBuildRunner &runner)
    {
        return WaitFor([&] { return runner.Status() != "running"; });
    }
#endif
}

// ==================== The gate ====================

TEST(HostBuildGateTest, OnlyAnAllowedHostWithAProjectAndToolsThatIsNotReadOnlyIsOpen)
{
    const HostBuildMode ready{.allowBuilds = true, .readOnly = false, .hasProject = true, .toolingFound = true};
    EXPECT_EQ(DecideHostBuildGate(ready), HostBuildGate::Open);

    // The defaults are closed
    EXPECT_EQ(DecideHostBuildGate({}), HostBuildGate::NotAllowed);

    HostBuildMode mode = ready;
    mode.allowBuilds = false;
    EXPECT_EQ(DecideHostBuildGate(mode), HostBuildGate::NotAllowed);

    mode = ready;
    mode.hasProject = false;
    EXPECT_EQ(DecideHostBuildGate(mode), HostBuildGate::NoProject);

    mode = ready;
    mode.toolingFound = false;
    EXPECT_EQ(DecideHostBuildGate(mode), HostBuildGate::NoTooling);

    // --read-only wins over everything, --allow-builds included
    mode = ready;
    mode.readOnly = true;
    EXPECT_EQ(DecideHostBuildGate(mode), HostBuildGate::ReadOnly);
    mode.allowBuilds = false;
    EXPECT_EQ(DecideHostBuildGate(mode), HostBuildGate::ReadOnly);
}

TEST(HostBuildGateTest, EveryClosedGateSaysWhyAndTheNamesAreTheSpecs)
{
    EXPECT_EQ(HostBuildGateName(HostBuildGate::Open), "open");
    EXPECT_EQ(HostBuildGateName(HostBuildGate::ReadOnly), "readOnly");
    EXPECT_EQ(HostBuildGateName(HostBuildGate::NotAllowed), "notAllowed");
    EXPECT_EQ(HostBuildGateName(HostBuildGate::NoProject), "noProject");
    EXPECT_EQ(HostBuildGateName(HostBuildGate::NoTooling), "noTooling");

    EXPECT_TRUE(HostBuildGateReason(HostBuildGate::Open).empty());
    for (const HostBuildGate gate : {HostBuildGate::ReadOnly, HostBuildGate::NotAllowed, HostBuildGate::NoProject,
                                     HostBuildGate::NoTooling})
    {
        const std::string_view reason = HostBuildGateReason(gate);
        EXPECT_FALSE(reason.empty()) << HostBuildGateName(gate);
        EXPECT_NE(reason.back(), '.') << "one sentence without a full stop: " << reason;
    }
    EXPECT_NE(HostBuildGateReason(HostBuildGate::NotAllowed).find("--allow-builds"), std::string_view::npos);
}

TEST(HostBuildGateTest, ToolingIsAvailableOnlyWithNodeAndAScript)
{
    BuildTooling tooling;
    EXPECT_FALSE(tooling.Available()) << "a default one has found nothing";
    tooling.node = "node";
    EXPECT_FALSE(tooling.Available());
    tooling.script = "n2build.mjs";
    EXPECT_TRUE(tooling.Available());
    tooling.unavailable = "Node.js was not found";
    EXPECT_FALSE(tooling.Available());
}

// ==================== The request ====================

TEST(BuildRequestTest, ATargetIsANameAndNothingElse)
{
    EXPECT_TRUE(ValidateBuildRequest({"windows", ""}).empty());
    EXPECT_TRUE(ValidateBuildRequest({"linux-arm64", "release"}).empty());
    EXPECT_TRUE(ValidateBuildRequest({"android", "debug"}).empty());

    for (const std::string bad : {std::string{}, std::string("-windows"), std::string("Windows"), std::string("a b"),
                                  std::string("a;b"), std::string("..\\x"), std::string("a/b"), std::string("--json"),
                                  std::string(65, 'a'), std::string("a\nb")})
    {
        EXPECT_FALSE(ValidateBuildRequest({bad, ""}).empty()) << bad;
    }
    EXPECT_TRUE(ValidateBuildRequest({std::string(64, 'a'), ""}).empty());
}

TEST(BuildRequestTest, AConfigurationIsEmptyDebugOrRelease)
{
    for (const std::string bad : {std::string("Debug"), std::string("rel"), std::string("--out"), std::string("release ")})
    {
        EXPECT_FALSE(ValidateBuildRequest({"windows", bad}).empty()) << bad;
    }
}

TEST(BuildRequestTest, N2buildIsGivenTheProjectTheHostOpenedAndNothingTheClientNamed)
{
    const fs::path project = fs::path("proj") / "game";
    const std::vector<std::string> plain = BuildArguments({"windows", ""}, project, false);
    EXPECT_EQ(plain, (std::vector<std::string>{"build", "--target", "windows", "--project", project.string(), "--json"}));

    const std::vector<std::string> release = BuildArguments({"linux", "release"}, project, false);
    EXPECT_EQ(release, (std::vector<std::string>{"build", "--target", "linux", "--project", project.string(), "--json",
                                                 "--config", "release"}));
}

TEST(BuildRequestTest, PluginsAreAllowedOnlyWhenTheHostWasStartedWithAllowPlugins)
{
    const auto without = BuildArguments({"windows", ""}, "proj", false);
    EXPECT_EQ(std::ranges::find(without, "--allow-plugins"), without.end());
    const auto with = BuildArguments({"windows", ""}, "proj", true);
    EXPECT_NE(std::ranges::find(with, "--allow-plugins"), with.end());
}

// ==================== The log ====================

TEST(BuildLogTest, LinesAreNumberedFromOneAndReadAfterASeq)
{
    BuildLog log;
    EXPECT_EQ(log.FirstSeq(), 1u);
    EXPECT_EQ(log.NextSeq(), 1u);
    EXPECT_TRUE(log.Since(0, 10).empty());

    log.Append("a");
    log.Append("b");
    log.Append("c");
    EXPECT_EQ(log.FirstSeq(), 1u);
    EXPECT_EQ(log.NextSeq(), 4u);

    const auto all = log.Since(0, 10);
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].seq, 1u);
    EXPECT_EQ(all[2].text, "c");

    const auto after = log.Since(2, 10);
    ASSERT_EQ(after.size(), 1u);
    EXPECT_EQ(after[0].text, "c");
    EXPECT_TRUE(log.Since(3, 10).empty());

    const auto limited = log.Since(0, 2);
    ASSERT_EQ(limited.size(), 2u);
    EXPECT_EQ(limited[1].text, "b");
}

TEST(BuildLogTest, TheOldestLineGoesWhenItIsFullAndALongLineIsCut)
{
    BuildLog log;
    for (std::size_t i = 0; i < BuildLog::MaxLines + 5; ++i)
    {
        log.Append("line " + std::to_string(i));
    }
    EXPECT_EQ(log.FirstSeq(), 6u);
    EXPECT_EQ(log.NextSeq(), static_cast<uint32_t>(BuildLog::MaxLines + 6));
    // A client that last saw seq 2 gets what is held, from the first line there is
    const auto held = log.Since(2, BuildLog::MaxLines * 2);
    ASSERT_EQ(held.size(), BuildLog::MaxLines);
    EXPECT_EQ(held.front().seq, 6u);
    EXPECT_EQ(held.front().text, "line 5");

    BuildLog longLine;
    longLine.Append(std::string(BuildLog::MaxLineBytes * 3, 'x'));
    EXPECT_EQ(longLine.Since(0, 1)[0].text.size(), BuildLog::MaxLineBytes);
}

TEST(BuildLogTest, ClearNumbersFromOneAgain)
{
    BuildLog log;
    log.Append("a");
    log.Clear();
    EXPECT_EQ(log.NextSeq(), 1u);
    EXPECT_TRUE(log.Since(0, 10).empty());
    log.Append("b");
    EXPECT_EQ(log.Since(0, 10)[0].seq, 1u);
}

// ==================== The process tree ====================

TEST(ProcessTreeTest, AProgramThatCannotBeStartedSaysSo)
{
    std::string error;
    const auto process = ProcessTree::Start(fs::temp_directory_path() / "n2-no-such-program-xyz", {}, error);
    EXPECT_TRUE(process == nullptr);
    EXPECT_FALSE(error.empty());
}

TEST(ProcessTreeTest, OutputAndTheExitCodeArrive)
{
    std::string error;
#ifdef _WIN32
    const auto process = ProcessTree::Start("C:\\Windows\\System32\\cmd.exe", {"/c", "echo", "hello"}, error);
#else
    const auto process = ProcessTree::Start("/bin/sh", {"-c", "echo hello; echo oops 1>&2; exit 3"}, error);
#endif
    ASSERT_NE(process, nullptr) << error;
    const std::string output = ReadAll(*process);
    EXPECT_NE(output.find("hello"), std::string::npos) << output;
#ifndef _WIN32
    EXPECT_NE(output.find("oops"), std::string::npos) << "stderr arrives with stdout: " << output;
    EXPECT_EQ(process->Wait(), 3);
#else
    EXPECT_EQ(process->Wait(), 0);
#endif
}

TEST(ProcessTreeTest, TerminateEndsAProgramThatWouldRunForAMinute)
{
    std::string error;
#ifdef _WIN32
    const auto process = ProcessTree::Start("C:\\Windows\\System32\\cmd.exe", {"/c", "ping", "-n", "60", "127.0.0.1"}, error);
#else
    const auto process = ProcessTree::Start("/bin/sh", {"-c", "sleep 60"}, error);
#endif
    ASSERT_NE(process, nullptr) << error;
    process->Terminate();
    process->Terminate(); // again: nothing
    const auto began = std::chrono::steady_clock::now();
    ReadAll(*process, 20000ms);
    process->Wait();
    EXPECT_LT(std::chrono::steady_clock::now() - began, 15s);
}

#ifndef _WIN32
// What a build starts (CMake, a compiler) goes with it: the child's own child is in the group that is ended
TEST(ProcessTreeTest, TerminateEndsWhatTheChildStarted)
{
    const TempFolder folder("tree");
    const fs::path pidFile = folder.root / "grandchild.pid";
    std::string error;
    const auto process =
        ProcessTree::Start("/bin/sh", {"-c", "sleep 60 & echo $! > '" + pidFile.string() + "'; wait"}, error);
    ASSERT_NE(process, nullptr) << error;
    ASSERT_TRUE(WaitFor([&] { return fs::exists(pidFile) && fs::file_size(pidFile) > 0; }));
    std::ifstream in(pidFile);
    long pid = 0;
    in >> pid;
    ASSERT_GT(pid, 1);
    ASSERT_EQ(kill(static_cast<pid_t>(pid), 0), 0) << "the grandchild runs";

    process->Terminate();
    ReadAll(*process, 20000ms);
    process->Wait();
    // Gone: a signal to it fails (it may linger as a zombie of the init process for a moment, so poll)
    EXPECT_TRUE(WaitFor([&] { return kill(static_cast<pid_t>(pid), 0) != 0; }, 10000ms));
}
#endif

// ==================== The runner ====================

#ifndef _WIN32

TEST(HostBuildRunnerTest, ABuildThatSucceedsKeepsItsLinesAndItsExitCode)
{
    HostBuildRunner runner(ShellConfig("echo first; echo '{\"type\":\"result\",\"ok\":true}'; exit 0"));
    EXPECT_EQ(runner.Status(), "idle");
    EXPECT_EQ(runner.State(0).at("id").get<int>(), 0);

    ASSERT_EQ(runner.Start({"windows", ""}), "");
    ASSERT_TRUE(WaitUntilDone(runner));

    const json state = runner.State(0);
    EXPECT_EQ(state.at("status").get<std::string>(), "succeeded");
    EXPECT_EQ(state.at("exitCode").get<int>(), 0);
    EXPECT_EQ(state.at("id").get<int>(), 1);
    EXPECT_EQ(state.at("target").get<std::string>(), "windows");
    EXPECT_TRUE(state.contains("endedAtMs"));
    ASSERT_EQ(state.at("lines").size(), 2u);
    EXPECT_EQ(state.at("lines")[0].at("text").get<std::string>(), "first");
    EXPECT_EQ(state.at("lines")[1].at("seq").get<int>(), 2);
    EXPECT_EQ(state.at("nextSeq").get<int>(), 3);

    // The state after the last line the client has seen carries no line
    EXPECT_TRUE(runner.State(2).at("lines").empty());
}

TEST(HostBuildRunnerTest, ABuildThatFailsSaysSoWithItsExitCode)
{
    HostBuildRunner runner(ShellConfig("echo boom; exit 3"));
    ASSERT_EQ(runner.Start({"linux", "release"}), "");
    ASSERT_TRUE(WaitUntilDone(runner));
    const json state = runner.State(0);
    EXPECT_EQ(state.at("status").get<std::string>(), "failed");
    EXPECT_EQ(state.at("exitCode").get<int>(), 3);
    EXPECT_EQ(state.at("config").get<std::string>(), "release");
}

TEST(HostBuildRunnerTest, N2buildIsGivenTheArgumentsTheHostBuiltAndNoOthers)
{
    HostBuildRunner plain(ShellConfig("shift; echo \"$@\"", "/proj", false));
    ASSERT_EQ(plain.Start({"windows", "release"}), "");
    ASSERT_TRUE(WaitUntilDone(plain));
    EXPECT_EQ(plain.State(0).at("lines")[0].at("text").get<std::string>(),
              "--target windows --project /proj --json --config release");

    HostBuildRunner withPlugins(ShellConfig("shift; echo \"$@\"", "/proj", true));
    ASSERT_EQ(withPlugins.Start({"windows", ""}), "");
    ASSERT_TRUE(WaitUntilDone(withPlugins));
    EXPECT_EQ(withPlugins.State(0).at("lines")[0].at("text").get<std::string>(),
              "--target windows --project /proj --json --allow-plugins");
}

TEST(HostBuildRunnerTest, ABadRequestStartsNothing)
{
    HostBuildRunner runner(ShellConfig("echo should not run"));
    EXPECT_FALSE(runner.Start({"Windows; rm -rf", ""}).empty());
    EXPECT_FALSE(runner.Start({"windows", "--out=/x"}).empty());
    EXPECT_EQ(runner.Status(), "idle");
}

TEST(HostBuildRunnerTest, OneBuildAtATimeAndCancelEndsIt)
{
    HostBuildRunner runner(ShellConfig("echo started; sleep 60"));
    ASSERT_EQ(runner.Start({"windows", ""}), "");
    EXPECT_EQ(runner.Status(), "running");

    const std::string second = runner.Start({"linux", ""});
    EXPECT_NE(second.find("already running"), std::string::npos) << second;
    EXPECT_EQ(runner.State(0).at("target").get<std::string>(), "windows") << "the running build is untouched";

    ASSERT_TRUE(WaitFor([&] { return runner.State(0).at("lines").size() == 1; }));
    runner.Cancel();
    ASSERT_TRUE(WaitUntilDone(runner));
    EXPECT_EQ(runner.State(0).at("status").get<std::string>(), "cancelled");

    // A new build can start after it, and its log starts again
    ASSERT_EQ(runner.Start({"linux", ""}), "");
    EXPECT_EQ(runner.State(0).at("id").get<int>(), 2);
    EXPECT_LE(runner.State(0).at("nextSeq").get<int>(), 2);
    runner.Cancel();
    ASSERT_TRUE(WaitUntilDone(runner));
}

TEST(HostBuildRunnerTest, CancelWithNothingRunningDoesNothing)
{
    HostBuildRunner runner(ShellConfig("exit 0"));
    runner.Cancel();
    EXPECT_EQ(runner.Status(), "idle");
}

// ==================== Serving the web package (1.42.0) ====================

TEST(HostBuildRequestTest, OnlyTheWebTargetIsServedAndNeverWithAnArchive)
{
    EXPECT_TRUE(ValidateBuildRequest({"web", "", "", true}).empty());
    EXPECT_TRUE(ValidateBuildRequest({"web", "release", "", true}).empty());
    EXPECT_FALSE(ValidateBuildRequest({"linux", "", "", true}).empty()) << "the host has no display for a native game";
    EXPECT_FALSE(ValidateBuildRequest({"web", "", "zip", true}).empty());
    EXPECT_TRUE(ValidateBuildRequest({"linux", "", "", false}).empty()) << "an ordinary build is as before";

    const std::vector<std::string> served = BuildArguments({"web", "release", "", true}, "/proj", false);
    EXPECT_EQ(served, (std::vector<std::string>{"run", "--target", "web", "--project", "/proj", "--json", "--port", "0",
                                                "--config", "release"}));
    EXPECT_EQ(BuildArguments({"web", "", "", false}, "/proj", true).front(), "build");
}

// A script that stands in for n2build run: the result line of a served package, then it waits like the server does
static std::string ServingScript(const std::string &url)
{
    return "case \"$1\" in run) echo '{\"type\":\"result\",\"ok\":true,\"output\":\"/x\",\"url\":\"" + url +
           "\",\"serving\":true}'; sleep 60 ;; *) echo '{\"type\":\"result\",\"ok\":true,\"url\":\"" + url +
           "\",\"serving\":true}' ;; esac";
}

TEST(HostBuildRunnerTest, AServedBuildReportsItsPortAndCancelEndsIt)
{
    HostBuildRunner runner(ShellConfig(ServingScript("http://127.0.0.1:43210/")));
    ASSERT_EQ(runner.Start({"web", "", "", true}), "");
    ASSERT_TRUE(WaitFor([&] { return runner.State(0).contains("servePort"); }));
    const json state = runner.State(0);
    EXPECT_EQ(state.at("status").get<std::string>(), "running") << "serving is a running build";
    EXPECT_TRUE(state.at("serving").get<bool>());
    EXPECT_EQ(state.at("servePort").get<int>(), 43210);
    EXPECT_NE(runner.Start({"web", "", "", true}).find("already running"), std::string::npos);

    runner.Cancel();
    ASSERT_TRUE(WaitUntilDone(runner));
    const json ended = runner.State(0);
    EXPECT_EQ(ended.at("status").get<std::string>(), "cancelled");
    EXPECT_FALSE(ended.contains("serving"));
    EXPECT_FALSE(ended.contains("servePort")) << "the port closed with the process tree";
}

TEST(HostBuildRunnerTest, AServedBuildEndsWhenItsSessionDoesButACompilingOneDoesNot)
{
    HostBuildRunner serving(ShellConfig(ServingScript("http://127.0.0.1:43211/")));
    ASSERT_EQ(serving.Start({"web", "", "", true}), "");
    ASSERT_TRUE(WaitFor([&] { return serving.State(0).contains("servePort"); }));
    serving.CancelServing();
    EXPECT_TRUE(WaitUntilDone(serving));

    HostBuildRunner compiling(ShellConfig("echo compiling; sleep 60"));
    ASSERT_EQ(compiling.Start({"web", "", "", true}), "");
    ASSERT_TRUE(WaitFor([&] { return compiling.State(0).at("lines").size() == 1; }));
    compiling.CancelServing();
    EXPECT_EQ(compiling.Status(), "running") << "no port yet: it is still a build, and builds outlive a session";
    compiling.Cancel();
    EXPECT_TRUE(WaitUntilDone(compiling));
}

TEST(HostBuildRunnerTest, OnlyALoopbackPortInRangeOfAServedBuildIsReported)
{
    for (const char *url : {"http://0.0.0.0:43212/", "http://example.com:43212/", "http://127.0.0.1:0/",
                            "http://127.0.0.1:65536/", "http://127.0.0.1:80x/", "http://127.0.0.1/", "https://127.0.0.1:4/",
                            "http://127.0.0.1:43212/../x", "http://127.0.0.1.evil.test:43212/"})
    {
        HostBuildRunner runner(ShellConfig(ServingScript(url) + "; sleep 1"));
        ASSERT_EQ(runner.Start({"web", "", "", true}), "") << url;
        ASSERT_TRUE(WaitFor([&] { return runner.State(0).at("lines").size() >= 1; }));
        EXPECT_FALSE(runner.State(0).contains("servePort")) << url;
        runner.Cancel();
        EXPECT_TRUE(WaitUntilDone(runner));
    }
}

TEST(HostBuildRunnerTest, ABuildThatWasNotAskedToServeNeverReportsAPort)
{
    HostBuildRunner runner(ShellConfig(ServingScript("http://127.0.0.1:43213/") + "; sleep 60"));
    ASSERT_EQ(runner.Start({"web", "", "", false}), "");
    ASSERT_TRUE(WaitFor([&] { return runner.State(0).at("lines").size() >= 1; }));
    EXPECT_FALSE(runner.State(0).contains("servePort"));
    runner.Cancel();
    EXPECT_TRUE(WaitUntilDone(runner));
}

TEST(HostBuildRunnerTest, ARunnerDestroyedDuringABuildEndsItAndWaits)
{
    const TempFolder folder("destroy");
    const fs::path pidFile = folder.root / "child.pid";
    long pid = 0;
    {
        HostBuildRunner runner(ShellConfig("sleep 60 & echo $! > '" + pidFile.string() + "'; wait"));
        ASSERT_EQ(runner.Start({"windows", ""}), "");
        ASSERT_TRUE(WaitFor([&] { return fs::exists(pidFile) && fs::file_size(pidFile) > 0; }));
        std::ifstream in(pidFile);
        in >> pid;
        ASSERT_GT(pid, 1);
    }
    EXPECT_TRUE(WaitFor([&] { return kill(static_cast<pid_t>(pid), 0) != 0; }, 10000ms));
}

TEST(HostBuildRunnerTest, AProgramThatCannotBeStartedIsAFailedBuildWithTheReason)
{
    HostBuildRunner runner({.program = fs::temp_directory_path() / "n2-no-such-node-xyz", .prefix = {"n2build.mjs"},
                            .projectRoot = "/proj"});
    const std::string error = runner.Start({"windows", ""});
    EXPECT_FALSE(error.empty());
    const json state = runner.State(0);
    EXPECT_EQ(state.at("status").get<std::string>(), "failed");
    EXPECT_EQ(state.at("error").get<std::string>(), error);
    EXPECT_FALSE(state.contains("exitCode"));
    // And the next one is allowed
    EXPECT_FALSE(runner.Start({"windows", ""}).empty());
}

TEST(HostBuildRunnerTest, AQueryReadsN2buildsJsonLinesAndKeepsOtherLinesAsLog)
{
    HostBuildRunner runner(ShellConfig("echo '{\"type\":\"targets\",\"targets\":[]}'; echo plain words; exit 0"));
    const BuildQueryResult list = runner.List();
    EXPECT_TRUE(list.ok) << list.error;
    ASSERT_EQ(list.events.size(), 2u);
    EXPECT_EQ(list.events[0].at("type").get<std::string>(), "targets");
    EXPECT_EQ(list.events[1].at("type").get<std::string>(), "log");
    EXPECT_EQ(list.events[1].at("line").get<std::string>(), "plain words");
}

TEST(HostBuildRunnerTest, ADoctorThatFindsATargetNotReadyStillAnswers)
{
    HostBuildRunner runner(ShellConfig("echo '{\"type\":\"doctor\",\"ready\":false}'; exit 1"));
    const BuildQueryResult report = runner.Doctor("windows");
    EXPECT_TRUE(report.ok) << "a not-ready report is an answer, not an error";
    ASSERT_EQ(report.events.size(), 1u);

    HostBuildRunner silent(ShellConfig("exit 1"));
    const BuildQueryResult nothing = silent.Doctor("windows");
    EXPECT_FALSE(nothing.ok);
    EXPECT_FALSE(nothing.error.empty());

    EXPECT_FALSE(runner.Doctor("not a target").ok);
}

TEST(HostBuildRunnerTest, AQueryThatNeverAnswersIsEndedAtItsTimeout)
{
    HostBuildRunner runner(ShellConfig("sleep 60"));
    const auto began = std::chrono::steady_clock::now();
    const BuildQueryResult result = runner.List(500ms);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
    EXPECT_LT(std::chrono::steady_clock::now() - began, 20s);
}

#endif

// ==================== The commands ====================

TEST(BuildCommandsTest, AreAdminOnlyAndNotForAPlayHostOrAnExtension)
{
    for (const CommandType command : {CommandType::BuildList, CommandType::BuildDoctor, CommandType::BuildStart,
                                      CommandType::BuildCancel, CommandType::GetBuildState, CommandType::BuildFiles,
                                      CommandType::BuildDelete})
    {
        const auto id = static_cast<uint8_t>(command);
        EXPECT_FALSE(EditorServer::IsReadCommand(id)) << EditorServer::CommandName(id);
        EXPECT_TRUE(EditorServer::IsEditOnlyCommand(id)) << EditorServer::CommandName(id);
        EXPECT_EQ(EditorServer::NestedCommandPolicy(id), false) << EditorServer::CommandName(id);
        EXPECT_TRUE(EditorServer::RoleAllows(TokenRole::Admin, id)) << EditorServer::CommandName(id);
        EXPECT_FALSE(EditorServer::RoleAllows(TokenRole::Editor, id)) << EditorServer::CommandName(id);
        EXPECT_FALSE(EditorServer::RoleAllows(TokenRole::Viewer, id)) << EditorServer::CommandName(id);
    }
    // Polled by the Build Settings panel while a build runs: no audit line per poll
    EXPECT_TRUE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::GetBuildState)));
    EXPECT_FALSE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::BuildStart)));
    // The list of build files is a read of the panel's, no audit line; a delete is audited
    EXPECT_TRUE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::BuildFiles)));
    EXPECT_FALSE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::BuildDelete)));
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "buildFiles"), capabilities.end());
}

// ==================== The files the builds left (1.41.0) ====================

namespace
{
    std::vector<uint8_t> DeletePayload(const json &ids)
    {
        BufferWriter writer;
        writer.WriteString(ids.dump());
        return writer.Release();
    }

    void PutFile(const fs::path &file, const std::string &text)
    {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    }

    /// A project whose .n2/out holds: windows-release/Game (a folder of 12 bytes), windows-release/game.zip (3 bytes),
    /// top.7z (2 bytes), notes.txt; and beside the project outside.txt, which no id may reach
    class BuildFilesOnAHostTest : public ::testing::Test
    {
    protected:
        BuildFilesOnAHostTest() : folder("files")
        {
            const auto created = IO::CreateProject(folder.root / "game");
            EXPECT_TRUE(created);
            server.SetProject(folder.root / "game", *created);
            out = folder.root / "game" / ".n2" / "out";
            PutFile(out / "windows-release" / "Game" / "a.bin", "12345");
            PutFile(out / "windows-release" / "Game" / "sub" / "b.bin", "1234567");
            PutFile(out / "windows-release" / "game.zip", "abc");
            PutFile(out / "top.7z", "xy");
            PutFile(out / "notes.txt", "n");
            PutFile(folder.root / "outside.txt", "SECRET");
            BuildTooling tooling;
            tooling.node = "node";
            tooling.script = "n2build.mjs";
            server.SetBuild(true, tooling, false);
        }

        static const json *Find(const json &info, const std::string &id)
        {
            for (const json &file : info.at("files"))
            {
                if (file.at("id").get<std::string>() == id)
                {
                    return &file;
                }
            }
            return nullptr;
        }

        TempFolder folder;
        EditorServer server;
        fs::path out;
    };
}

TEST_F(BuildFilesOnAHostTest, TheListNamesWhatTheBuildsLeftWithItsKindAndSize)
{
    const json info = Info(server, CommandType::BuildFiles);
    ASSERT_TRUE(info.at("ok").get<bool>()) << info.dump();
    EXPECT_EQ(info.at("files").size(), 4u);
    const json *package = Find(info, "windows-release/Game");
    ASSERT_NE(package, nullptr);
    EXPECT_EQ(package->at("kind").get<std::string>(), "package");
    EXPECT_EQ(package->at("size").get<uint64_t>(), 12u) << "a folder is the sum of what is inside";
    EXPECT_EQ(package->at("group").get<std::string>(), "windows-release");
    EXPECT_EQ(Find(info, "windows-release/game.zip")->at("kind").get<std::string>(), "archive");
    EXPECT_EQ(Find(info, "top.7z")->at("group").get<std::string>(), "");
    EXPECT_EQ(Find(info, "notes.txt")->at("kind").get<std::string>(), "file");
    EXPECT_EQ(info.at("totalBytes").get<uint64_t>(), 12u + 3u + 2u + 1u);
    EXPECT_GT(package->at("modifiedMs").get<int64_t>(), 0);
}

TEST_F(BuildFilesOnAHostTest, ADeleteRemovesOnlyWhatTheListHasAndSaysWhatItDid)
{
    const json answer = Info(server, CommandType::BuildDelete,
                             DeletePayload(json::array({"windows-release/Game", "top.7z", "../../outside.txt",
                                                        "windows-release/nope", "top.7z", "/etc/passwd"})));
    ASSERT_TRUE(answer.at("ok").get<bool>()) << answer.dump();
    EXPECT_EQ(answer.at("deleted"), json::array({"windows-release/Game", "top.7z"})) << "named twice, deleted once";
    ASSERT_EQ(answer.at("failed").size(), 3u);
    EXPECT_FALSE(fs::exists(out / "windows-release" / "Game"));
    EXPECT_FALSE(fs::exists(out / "top.7z"));
    EXPECT_TRUE(fs::exists(out / "windows-release" / "game.zip"));
    EXPECT_TRUE(fs::exists(folder.root / "outside.txt")) << "nothing outside .n2/out is reachable";
    EXPECT_EQ(answer.at("files").size(), 2u) << "the answer carries the list after the deletion";
}

TEST_F(BuildFilesOnAHostTest, ABadRequestDeletesNothing)
{
    for (const json &bad : {json::object(), json("top.7z"), json::array({1, 2}), json::array({json::array()})})
    {
        const json answer = Info(server, CommandType::BuildDelete, DeletePayload(bad));
        EXPECT_FALSE(answer.at("ok").get<bool>()) << bad.dump();
        EXPECT_FALSE(answer.at("error").get<std::string>().empty());
    }
    json many = json::array();
    for (int i = 0; i < 201; ++i)
    {
        many.push_back("x" + std::to_string(i));
    }
    EXPECT_FALSE(Info(server, CommandType::BuildDelete, DeletePayload(many)).at("ok").get<bool>());
    EXPECT_TRUE(fs::exists(out / "top.7z"));
}

TEST_F(BuildFilesOnAHostTest, ALinkIsListedAsOneAndOnlyTheLinkIsRemoved)
{
    std::error_code error;
    fs::create_directory_symlink(folder.root / "game", out / "windows-release" / "linked", error);
    if (error)
    {
        GTEST_SKIP() << "symbolic links are not available here: " << error.message();
    }
    const json info = Info(server, CommandType::BuildFiles);
    const json *link = Find(info, "windows-release/linked");
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->at("kind").get<std::string>(), "link");
    const json answer = Info(server, CommandType::BuildDelete, DeletePayload(json::array({"windows-release/linked"})));
    EXPECT_EQ(answer.at("deleted"), json::array({"windows-release/linked"}));
    EXPECT_TRUE(fs::exists(folder.root / "game" / ".n2")) << "what the link pointed at is untouched";
}

TEST(BuildFilesTest, ANeverBuiltProjectHasAnEmptyListAndAClosedHostCarriesNoFiles)
{
    const TempFolder folder("filesempty");
    const auto created = IO::CreateProject(folder.root / "game");
    ASSERT_TRUE(created) << created.error().message;
    EditorServer server;
    server.SetProject(folder.root / "game", *created);
    const json closed = Info(server, CommandType::BuildFiles);
    EXPECT_EQ(closed.at("gate").get<std::string>(), "notAllowed");
    EXPECT_FALSE(closed.at("ok").get<bool>());
    EXPECT_FALSE(closed.contains("files"));
    EXPECT_FALSE(Info(server, CommandType::BuildDelete, DeletePayload(json::array({"x"}))).at("ok").get<bool>());

    BuildTooling tooling;
    tooling.node = "node";
    tooling.script = "n2build.mjs";
    server.SetBuild(true, tooling, false);
    const json open = Info(server, CommandType::BuildFiles);
    EXPECT_TRUE(open.at("ok").get<bool>()) << open.dump();
    EXPECT_TRUE(open.at("files").empty());
    EXPECT_EQ(open.at("totalBytes").get<uint64_t>(), 0u);
}

TEST(BuildCommandsTest, HelloListsTheCapability)
{
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "remoteBuild"), capabilities.end());
}

TEST(BuildCommandsTest, WithoutAProjectTheyAreAnError)
{
    EditorServer server;
    EXPECT_EQ(Execute(server, CommandType::BuildList).type, ErrorType);
    EXPECT_EQ(Execute(server, CommandType::GetBuildState, StatePayload(0)).type, ErrorType);
}

TEST(BuildCommandsTest, AHostNobodyAllowedBuildsNothingAndSaysWhy)
{
    const TempFolder folder("closed");
    const auto created = IO::CreateProject(folder.root / "game");
    ASSERT_TRUE(created) << created.error().message;
    EditorServer server;
    server.SetProject(folder.root / "game", *created);

    for (const CommandType command : {CommandType::BuildList, CommandType::BuildCancel})
    {
        const json info = Info(server, command);
        EXPECT_EQ(info.at("gate").get<std::string>(), "notAllowed");
        EXPECT_FALSE(info.at("allowed").get<bool>());
        EXPECT_FALSE(info.at("ok").get<bool>());
        EXPECT_NE(info.at("reason").get<std::string>().find("--allow-builds"), std::string::npos);
        EXPECT_FALSE(info.contains("state"));
    }
    const json started = Info(server, CommandType::BuildStart, StartPayload("windows"));
    EXPECT_FALSE(started.at("ok").get<bool>());
    EXPECT_FALSE(started.contains("state")) << "nothing started";
}

TEST(HostBuildRequestTest, AnArchiveIsEmptyZipOr7zAndGivesN2buildItsFlag)
{
    EXPECT_TRUE(ValidateBuildRequest({"windows", "", "zip"}).empty());
    EXPECT_TRUE(ValidateBuildRequest({"windows", "release", "7z"}).empty());
    EXPECT_TRUE(ValidateBuildRequest({"windows", "", ""}).empty());
    EXPECT_FALSE(ValidateBuildRequest({"windows", "", "tar"}).empty());
    EXPECT_FALSE(ValidateBuildRequest({"windows", "", "zip --out /etc"}).empty());

    const std::vector<std::string> withArchive = BuildArguments({"windows", "", "zip"}, "/proj", false);
    const auto flag = std::ranges::find(withArchive, "--archive");
    ASSERT_NE(flag, withArchive.end());
    ASSERT_NE(flag + 1, withArchive.end());
    EXPECT_EQ(*(flag + 1), "zip");
    const std::vector<std::string> without = BuildArguments({"windows", "", ""}, "/proj", false);
    EXPECT_EQ(std::ranges::find(without, "--archive"), without.end());
}

TEST(BuildCommandsTest, ADownloadOnAHostThatDoesNotBuildIsClosedAndCarriesNoBytes)
{
    const TempFolder folder("artifactclosed");
    const auto created = IO::CreateProject(folder.root / "game");
    ASSERT_TRUE(created) << created.error().message;
    EditorServer server;
    server.SetProject(folder.root / "game", *created);
    const Response response = Execute(server, CommandType::BuildArtifact, ArtifactPayload(0, 0, 16));
    ASSERT_EQ(response.type, static_cast<uint8_t>(ResponseType::BuildArtifact)) << response.Text();
    const Artifact answer = DecodeArtifact(response);
    EXPECT_EQ(answer.info.at("gate").get<std::string>(), "notAllowed");
    EXPECT_FALSE(answer.info.at("ok").get<bool>());
    EXPECT_TRUE(answer.data.empty());
}

TEST(BuildCommandsTest, AnAllowedHostWithoutTheToolsSaysWhichAreMissing)
{
    const TempFolder folder("notooling");
    const auto created = IO::CreateProject(folder.root / "game");
    ASSERT_TRUE(created) << created.error().message;
    EditorServer server;
    server.SetProject(folder.root / "game", *created);
    BuildTooling tooling;
    tooling.unavailable = "Node.js was not found (put node on PATH or set N2ENGINE_NODE): n2build runs on it";
    server.SetBuild(true, tooling, false);

    const json info = Info(server, CommandType::BuildList);
    EXPECT_EQ(info.at("gate").get<std::string>(), "noTooling");
    EXPECT_TRUE(info.at("allowed").get<bool>());
    EXPECT_EQ(info.at("detail").get<std::string>(), tooling.unavailable);
}

#ifndef _WIN32

// A script stands in for n2build: `sh <script> <command> ...`
class BuildCommandsOnAHostTest : public ::testing::Test
{
protected:
    BuildCommandsOnAHostTest() : folder("host")
    {
        const auto created = IO::CreateProject(folder.root / "game");
        EXPECT_TRUE(created);
        server.SetProject(folder.root / "game", *created);
        script = folder.root / "fake-n2build.sh";
        std::ofstream(script) << "case \"$1\" in\n"
                                 "  list) echo '{\"type\":\"targets\",\"targets\":[{\"name\":\"linux\"}]}' ;;\n"
                                 "  doctor) echo \"{\\\"type\\\":\\\"doctor\\\",\\\"target\\\":\\\"$3\\\"}\" ; exit 1 ;;\n"
                                 "  build) echo building \"$@\" ;;\n"
                                 "esac\n";
        BuildTooling tooling;
        tooling.node = "/bin/sh";
        tooling.script = script;
        server.SetBuild(true, tooling, false);
    }

    TempFolder folder;
    EditorServer server;
    fs::path script;
};

TEST_F(BuildCommandsOnAHostTest, ListAndDoctorAnswerWithN2buildsEvents)
{
    const json list = Info(server, CommandType::BuildList);
    EXPECT_EQ(list.at("gate").get<std::string>(), "open");
    EXPECT_TRUE(list.at("ok").get<bool>());
    ASSERT_EQ(list.at("events").size(), 1u);
    EXPECT_EQ(list.at("events")[0].at("targets")[0].at("name").get<std::string>(), "linux");

    BufferWriter target;
    target.WriteString("linux");
    const json doctor = Info(server, CommandType::BuildDoctor, target.Release());
    EXPECT_TRUE(doctor.at("ok").get<bool>());
    EXPECT_EQ(doctor.at("events")[0].at("target").get<std::string>(), "linux");

    BufferWriter bad;
    bad.WriteString("../escape");
    const json refused = Info(server, CommandType::BuildDoctor, bad.Release());
    EXPECT_FALSE(refused.at("ok").get<bool>());
}

TEST_F(BuildCommandsOnAHostTest, StartRunsABuildThatGetBuildStateFollows)
{
    EXPECT_EQ(Info(server, CommandType::GetBuildState, StatePayload(0)).at("state").at("status").get<std::string>(), "idle");

    const json started = Info(server, CommandType::BuildStart, StartPayload("linux", "release"));
    EXPECT_TRUE(started.at("ok").get<bool>());
    EXPECT_EQ(started.at("state").at("target").get<std::string>(), "linux");
    EXPECT_TRUE(started.at("state").at("lines").empty()) << "the answer to a start carries no log";

    json state;
    ASSERT_TRUE(WaitFor([&] {
        state = Info(server, CommandType::GetBuildState, StatePayload(0)).at("state");
        return state.at("status").get<std::string>() != "running";
    }));
    EXPECT_EQ(state.at("status").get<std::string>(), "succeeded");
    ASSERT_EQ(state.at("lines").size(), 1u);
    const std::string line = state.at("lines")[0].at("text").get<std::string>();
    EXPECT_NE(line.find("--target linux"), std::string::npos) << line;
    EXPECT_NE(line.find("--config release"), std::string::npos) << line;
    EXPECT_EQ(line.find("--allow-plugins"), std::string::npos) << "the host was not started with --allow-plugins";

    // afterSeq is the newest line the client has: from 0 the one line, from its seq nothing new
    EXPECT_EQ(Info(server, CommandType::GetBuildState, StatePayload(0)).at("state").at("lines").size(), 1u);
    EXPECT_TRUE(Info(server, CommandType::GetBuildState, StatePayload(state.at("lines")[0].at("seq").get<uint32_t>()))
                    .at("state").at("lines").empty());
    EXPECT_TRUE(Info(server, CommandType::GetBuildState, StatePayload(state.at("nextSeq").get<uint32_t>()))
                    .at("state").at("lines").empty());
}

TEST_F(BuildCommandsOnAHostTest, ABadTargetOrASecondBuildIsRefusedInTheAnswer)
{
    const json bad = Info(server, CommandType::BuildStart, StartPayload("a;b"));
    EXPECT_FALSE(bad.at("ok").get<bool>());
    EXPECT_FALSE(bad.at("error").get<std::string>().empty());
}

// A script that stands in for n2build and makes the archive it was asked for: `game.zip` of ten bytes in the project's
// .n2/out, and the result line that names it. With "--target outside" it names a file beside the project instead.
class BuildArtifactOnAHostTest : public ::testing::Test
{
protected:
    BuildArtifactOnAHostTest() : folder("artifact")
    {
        const auto created = IO::CreateProject(folder.root / "game");
        EXPECT_TRUE(created);
        server.SetProject(folder.root / "game", *created);
        std::ofstream(folder.root / "outside.zip") << "SECRET";
        script = folder.root / "fake-n2build.sh";
        std::ofstream(script) << R"SH(case "$1" in
  build)
    proj=""; archive=""; target=""
    while [ $# -gt 0 ]; do
      case "$1" in
        --project) proj="$2" ;;
        --archive) archive="$2" ;;
        --target) target="$2" ;;
      esac
      shift
    done
    mkdir -p "$proj/.n2/out"
    if [ "$target" = outside ]; then
      echo '{"type":"result","ok":true,"archive":"'"$proj"'/../outside.zip"}'
    elif [ -n "$archive" ]; then
      printf 'ABCDEFGHIJ' > "$proj/.n2/out/game.$archive"
      echo '{"type":"result","ok":true,"archive":"'"$proj"'/.n2/out/game.'"$archive"'"}'
    else
      echo '{"type":"result","ok":true}'
    fi ;;
esac
)SH";
        BuildTooling tooling;
        tooling.node = "/bin/sh";
        tooling.script = script;
        server.SetBuild(true, tooling, false);
    }

    /// Builds and waits for the end; the build's id
    uint32_t Build(const std::string &target, const std::string &archive)
    {
        const json started = Info(server, CommandType::BuildStart, StartPayloadWithArchive(target, archive));
        EXPECT_TRUE(started.at("ok").get<bool>()) << started.dump();
        const uint32_t id = started.at("state").at("id").get<uint32_t>();
        EXPECT_TRUE(WaitFor([&] {
            return Info(server, CommandType::GetBuildState, StatePayload(0)).at("state").at("status").get<std::string>() !=
                   "running";
        }));
        return id;
    }

    Artifact Read(const uint32_t buildId, const uint32_t offset, const uint32_t maxBytes)
    {
        const Response response = Execute(server, CommandType::BuildArtifact, ArtifactPayload(buildId, offset, maxBytes));
        EXPECT_EQ(response.type, static_cast<uint8_t>(ResponseType::BuildArtifact)) << response.Text();
        return DecodeArtifact(response);
    }

    TempFolder folder;
    EditorServer server;
    fs::path script;
};

TEST_F(BuildArtifactOnAHostTest, TheArchiveIsReadInChunksFromOffsetZeroToItsSize)
{
    const uint32_t id = Build("linux", "zip");
    const Artifact first = Read(0, 0, 4);
    ASSERT_TRUE(first.info.at("ok").get<bool>()) << first.info.dump();
    EXPECT_EQ(first.info.at("name").get<std::string>(), "game.zip");
    EXPECT_EQ(first.info.at("size").get<uint64_t>(), 10u);
    EXPECT_EQ(first.info.at("buildId").get<uint32_t>(), id);
    EXPECT_EQ(first.data, "ABCD");

    const Artifact rest = Read(id, 4, 1000);
    EXPECT_TRUE(rest.info.at("ok").get<bool>());
    EXPECT_EQ(rest.data, "EFGHIJ");
    EXPECT_EQ(rest.info.at("offset").get<uint32_t>(), 4u);

    const Artifact end = Read(id, 10, 8);
    EXPECT_TRUE(end.info.at("ok").get<bool>()) << "the end is an empty chunk, not an error";
    EXPECT_TRUE(end.data.empty());

    const Artifact past = Read(id, 11, 8);
    EXPECT_FALSE(past.info.at("ok").get<bool>());
    EXPECT_TRUE(past.data.empty());
}

TEST_F(BuildArtifactOnAHostTest, WithoutAnArchiveOrForAnotherBuildOrWhileRunningNothingIsServed)
{
    const uint32_t first = Build("linux", "zip");
    const uint32_t second = Build("linux", "");
    EXPECT_GT(second, first);
    const Artifact none = Read(0, 0, 4);
    EXPECT_FALSE(none.info.at("ok").get<bool>()) << "the last build made no archive";
    EXPECT_FALSE(none.info.at("error").get<std::string>().empty());

    Build("linux", "7z");
    EXPECT_FALSE(Read(first, 0, 4).info.at("ok").get<bool>()) << "only the newest build's archive is held";
    const Artifact sevenZip = Read(0, 0, 3);
    EXPECT_EQ(sevenZip.info.at("name").get<std::string>(), "game.7z");
    EXPECT_EQ(sevenZip.data, "ABC");
}

TEST_F(BuildArtifactOnAHostTest, AFileOutsideTheProjectsOutputFolderIsNeverServed)
{
    Build("outside", "zip");
    const Artifact answer = Read(0, 0, 100);
    EXPECT_FALSE(answer.info.at("ok").get<bool>());
    EXPECT_NE(answer.info.at("error").get<std::string>().find("outside"), std::string::npos);
    EXPECT_TRUE(answer.data.empty());
    EXPECT_EQ(answer.data.find("SECRET"), std::string::npos);
}

#endif

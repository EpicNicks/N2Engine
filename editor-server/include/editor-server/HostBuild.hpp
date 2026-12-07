#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace N2Engine::Editor
{
    /**
     * The editor host's gate for building the project on the host's own machine (issue #520, protocol 1.38.0;
     * docs/logging-and-editor.html#host-build). A build compiles and packages the project with n2build, which runs CMake
     * and a compiler (and, for a project with native plugins, those plugins' build scripts), so a host builds nothing unless
     * whoever started it said so (--allow-builds) and a --read-only host never does. The gate is decided once, from the
     * command line, the project and the tools found; nothing a client sends reaches it.
     */
    enum class HostBuildGate
    {
        /// Started with --allow-builds, not read-only, with a project and Node and n2build found
        Open,
        /// --read-only: never builds, with or without --allow-builds
        ReadOnly,
        /// Started without --allow-builds
        NotAllowed,
        /// No --project: there is nothing to build
        NoProject,
        /// Allowed, but Node or tools/n2build/n2build.mjs was not found (HostBuildGateReason of the host says what to set)
        NoTooling,
    };

    /// What the gate is decided from; every default is the closed one
    struct HostBuildMode
    {
        /// --allow-builds
        bool allowBuilds = false;
        /// --read-only
        bool readOnly = false;
        /// The host has a project (--project)
        bool hasProject = false;
        /// Node and n2build were found
        bool toolingFound = false;
    };

    /// The first that applies of ReadOnly, NotAllowed, NoProject and NoTooling; Open when none does
    [[nodiscard]] HostBuildGate DecideHostBuildGate(const HostBuildMode &mode);
    /// "open", "readOnly", "notAllowed", "noProject" or "noTooling": BuildInfo's gate
    [[nodiscard]] std::string_view HostBuildGateName(HostBuildGate gate);
    /// Why a closed gate builds nothing, as one sentence without a full stop; empty for Open
    [[nodiscard]] std::string_view HostBuildGateReason(HostBuildGate gate);

    /// Node and n2build, which the host runs; neither is part of the host. Node is N2ENGINE_NODE, then PATH. n2build is
    /// N2BUILD_PATH, then tools/n2build/n2build.mjs in a folder above the project, the working folder or the executable's folder
    /// (the engine checkout), searched the way the shader cook finds its own script (ShaderCook::FindTooling)
    struct BuildTooling
    {
        std::filesystem::path node;
        std::filesystem::path script;
        /// Empty when a build can run; else what was not found and what to set (it names no path of a client's)
        std::string unavailable;
        [[nodiscard]] bool Available() const { return unavailable.empty() && !node.empty() && !script.empty(); }
    };

    /// Looks for Node and n2build; `searchFrom` are folders whose ancestors are searched for the script
    [[nodiscard]] BuildTooling FindBuildTooling(const std::vector<std::filesystem::path> &searchFrom);

    /// What a client asks for: build one target of the open project. Nothing else: no path, no program, no output folder,
    /// no archive name, and no run (the host builds, and may pack the package into an archive; it never runs the game)
    struct BuildRequest
    {
        /// A target name of n2build list: lower case letters, digits and '-', at most 64
        std::string target;
        /// "" (the project's own, else n2build's default), "debug" or "release"
        std::string config;
        /// "" (no archive), "zip" or "7z" (n2build --archive): since 1.40.0 BuildArtifact can read the archive
        std::string archive;
        /// Since 1.42.0, the web target only: build it and then serve the package on the host's loopback address
        /// (`n2build run --target web --port 0`). The build stays "running" while it serves; BuildCancel ends it, and so does
        /// the session that started it going away. A served build makes no archive.
        bool serve = false;
    };

    /// One chunk of the last build's archive, as BuildArtifact answers it
    struct BuildArtifactChunk
    {
        /// The archive's file name (no folder)
        std::string name;
        /// The archive's whole size in bytes
        uint64_t size = 0;
        /// BuildState.id of the build it belongs to
        uint32_t buildId = 0;
        std::vector<uint8_t> data;
    };

    /// One thing a build left under the project's .n2/out, as BuildFiles lists it (since 1.41.0)
    struct BuildFileEntry
    {
        /// What a client names to delete it: the path under .n2/out with '/' ("windows-release/Game", "game.zip"). Never a
        /// path a client can make up: the host matches it against a fresh listing and deletes the path it found itself.
        std::string id;
        std::string name;
        /// The folder under .n2/out the entry is in (a target and configuration, "windows-release"), empty at the top
        std::string group;
        /// "package" (a folder), "archive" (a .zip or .7z), "file" or "link" (a symbolic link: only the link is ever removed)
        std::string kind;
        /// Bytes (a folder: the sum of what is inside, links not followed)
        uint64_t size = 0;
        /// Last modified, Unix milliseconds
        int64_t modifiedMs = 0;
        /// The archive the newest build made (the one BuildArtifact serves)
        bool current = false;
        std::filesystem::path path;
    };

    /// Why the request would not be run, empty when it is fine
    [[nodiscard]] std::string ValidateBuildRequest(const BuildRequest &request);

    /// n2build's arguments for a validated request: `build --target T --project DIR --json [--config C] [--allow-plugins]`
    /// (`run --target web --project DIR --json --port 0 [--config C] [--allow-plugins]` for a served one).
    /// --allow-plugins only when the host itself was started with it: a client never authorises native code on the host
    [[nodiscard]] std::vector<std::string> BuildArguments(const BuildRequest &request,
                                                          const std::filesystem::path &projectRoot, bool allowPlugins);

    /// The output lines of one build, numbered from 1 and bounded: when it is full the oldest line goes. A line is cut to
    /// MaxLineBytes. Thread-safe.
    class BuildLog
    {
    public:
        static constexpr std::size_t MaxLines = 4000;
        static constexpr std::size_t MaxLineBytes = 4096;

        struct Line
        {
            uint32_t seq = 0;
            std::string text;
        };

        void Append(std::string text);
        /// Forgets every line and numbers from 1 again
        void Clear();
        /// The seq of the oldest line still held (NextSeq() when none)
        [[nodiscard]] uint32_t FirstSeq() const;
        /// The seq the next line gets
        [[nodiscard]] uint32_t NextSeq() const;
        /// The lines after afterSeq (all held when it is older than the first), at most maxLines of them, oldest first
        [[nodiscard]] std::vector<Line> Since(uint32_t afterSeq, std::size_t maxLines) const;

    private:
        mutable std::mutex _mutex;
        std::deque<Line> _lines;
        uint32_t _next = 1;
    };

    /// What ProcessTree::Start takes besides the program and its arguments
    struct ProcessTreeOptions
    {
        /// Variables the child has besides this process's own (replacing one of the same name). POSIX only: a Windows
        /// Start with any is refused
        std::vector<std::pair<std::string, std::string>> environment;
        /// The child's stdin is a pipe that stays open until the tree is destroyed or this process dies (so
        /// --exit-on-stdin-eof ends it then) instead of reading nothing. On Windows the Job already ends it
        bool keepInputOpen = false;
    };

    /// One child process and everything it starts, which end together: a Windows Job object with kill-on-close (the child
    /// gets only the handles it needs), a POSIX process group of its own (SIGTERM, then SIGKILL when it has not gone). Its
    /// stdout and stderr arrive together, and it reads nothing. Internal to HostBuildRunner; public so the tests can run it.
    class ProcessTree
    {
    public:
        ~ProcessTree();
        ProcessTree(const ProcessTree &) = delete;
        ProcessTree &operator=(const ProcessTree &) = delete;

        /// Starts program with arguments (no shell); null with `error` saying why when it could not be
        [[nodiscard]] static std::unique_ptr<ProcessTree> Start(const std::filesystem::path &program,
                                                                const std::vector<std::string> &arguments,
                                                                std::string &error,
                                                                const ProcessTreeOptions &options = {});

        /// Appends what the child wrote, waiting up to `wait` for some. False once the child is gone and everything it wrote
        /// has been read. Call from one thread.
        bool Read(std::string &output, std::chrono::milliseconds wait);
        /// Ends the child and everything it started. Safe from any thread, and again.
        void Terminate();
        /// The exit code, after Read returned false (waits for the child; a child killed by a signal is 128 + signal)
        [[nodiscard]] int Wait();

    private:
        struct Impl;
        explicit ProcessTree(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> _impl;
    };

    /// What one n2build query (list, doctor) answered
    struct BuildQueryResult
    {
        bool ok = false;
        /// Why it did not run or did not finish, empty when ok
        std::string error;
        /// n2build's --json lines as objects (a line that is not JSON is {"type":"log","line":...})
        nlohmann::json events = nlohmann::json::array();
    };

    /**
     * Runs n2build for the editor: one build at a time per host, on a thread of its own, so the session thread never waits
     * for a compiler. The host owns the build, not the session: a client that reconnects, or another one that takes the
     * session over, reads the same state and log (GetBuildState). Cancel ends n2build and every process it started. A build
     * still running when the runner is destroyed is cancelled and joined.
     */
    class HostBuildRunner
    {
    public:
        struct Config
        {
            /// The program that runs the script: Node
            std::filesystem::path program;
            /// Arguments before n2build's own: the script (tests put a shell's `-c` and its text here)
            std::vector<std::string> prefix;
            std::filesystem::path projectRoot;
            /// The host was started with --allow-plugins
            bool allowPlugins = false;
        };

        explicit HostBuildRunner(Config config);
        ~HostBuildRunner();
        HostBuildRunner(const HostBuildRunner &) = delete;
        HostBuildRunner &operator=(const HostBuildRunner &) = delete;

        /// `n2build list --json`, waiting for it (up to a minute): a host answers it on the session thread, which it
        /// holds for that long at most
        [[nodiscard]] BuildQueryResult List(std::chrono::milliseconds timeout = std::chrono::seconds(60));
        /// `n2build doctor --target T --json`, the same way (it starts the toolchain's environment script, which can take a
        /// few seconds)
        [[nodiscard]] BuildQueryResult Doctor(const std::string &target,
                                              std::chrono::milliseconds timeout = std::chrono::seconds(60));

        /// Starts a build; empty when it started, else why not (a bad request, or one is already running)
        [[nodiscard]] std::string Start(const BuildRequest &request);
        /// One chunk of the archive the last build made, which must have succeeded and been asked for one (BuildRequest.archive).
        /// buildId 0 means the last build, any other must be it. maxBytes is cut to MaxArtifactChunk. The path is the one
        /// n2build reported in its result, and only a regular file inside the project's own .n2/out is ever read. Empty when it
        /// worked, else why not.
        [[nodiscard]] std::string ReadArtifact(uint32_t buildId, uint32_t offset, uint32_t maxBytes,
                                               BuildArtifactChunk &chunk) const;

        static constexpr uint32_t MaxArtifactChunk = 4u * 1024u * 1024u;

        /// What the builds left under the project's .n2/out (BuildFiles, since 1.41.0): the entries one level below each
        /// target-and-configuration folder, and the files at the top. At most MaxListedFiles, newest first. Empty when it
        /// worked (and when there is no output folder yet), else why not.
        [[nodiscard]] std::string ListFiles(std::vector<BuildFileEntry> &files) const;
        /// Deletes the entries whose ids a fresh ListFiles has (BuildDelete, since 1.41.0). A folder goes with everything in
        /// it; a link goes alone. Refused (nothing deleted, the reason returned) while a build runs. `failed` holds the ids
        /// that are not entries (any more) or that the system would not remove, with why.
        [[nodiscard]] std::string DeleteFiles(const std::vector<std::string> &ids, std::vector<std::string> &deleted,
                                              std::vector<std::pair<std::string, std::string>> &failed);

        static constexpr std::size_t MaxListedFiles = 2000;
        static constexpr std::size_t MaxDeleteIds = 200;

        /// Ends the running build (nothing when none runs). The state turns to "cancelled" when the process tree is gone.
        void Cancel();
        /// Ends the build only when it is serving a web package (since 1.42.0): a served game never outlives the session that
        /// started it. A build that is still compiling, or any other, goes on.
        void CancelServing();
        /// The port the running build serves its package on, on 127.0.0.1 (the one State reports as servePort), else 0. The
        /// only port PortOpen ever connects to (since 1.43.0).
        [[nodiscard]] uint16_t ServedPort() const;
        /// "idle" before the first build, "running", then "succeeded", "failed" or "cancelled"
        [[nodiscard]] std::string Status() const;

        /// BuildState: id (one more for each build), status, serving and servePort (only while a served package listens; the
        /// port is the one n2build reported on 127.0.0.1), target, config, startedAtMs and endedAtMs (Unix ms; the end
        /// absent while it runs), exitCode (absent while it runs or when no process started), error (absent when none),
        /// firstSeq and nextSeq of the log, and the log's lines after afterSeq (at most MaxLinesPerReply): [{seq, text}]
        [[nodiscard]] nlohmann::json State(uint32_t afterSeq) const;

        static constexpr std::size_t MaxLinesPerReply = 1000;

    private:
        void RunBuild(uint32_t id);
        /// The port of "http://127.0.0.1:PORT/" (1..65535), 0 for any other address or form: the host never reports a port it
        /// did not read from the loopback address
        [[nodiscard]] static uint16_t ParseServedPort(const std::string &url);
        /// Keeps the archive path, or the served port, of n2build's successful result line
        void NoteResultLine(const std::string &line);
        [[nodiscard]] BuildQueryResult Query(std::vector<std::string> arguments, std::chrono::milliseconds timeout);

        Config _config;
        BuildLog _log;

        mutable std::mutex _mutex;
        std::string _status = "idle";
        uint32_t _id = 0;
        std::string _target;
        std::string _config_name;
        int64_t _startedAtMs = 0;
        int64_t _endedAtMs = 0;
        bool _hasExitCode = false;
        int _exitCode = 0;
        std::string _error;
        /// The archive n2build reported in its result line (a path on this machine), empty when there is none
        std::string _archive;
        /// The running build was started to serve (BuildRequest.serve), and the port it listens on, on 127.0.0.1 (since
        /// 1.42.0); 0 until n2build reports it and after the build ends
        bool _serve = false;
        uint16_t _servePort = 0;
        bool _cancelRequested = false;
        std::shared_ptr<ProcessTree> _process;
        std::thread _worker;
    };
}

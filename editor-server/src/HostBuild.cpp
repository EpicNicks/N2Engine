#include "editor-server/HostBuild.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <mach-o/dyld.h>
#define N2_BUILD_ENVIRON (*_NSGetEnviron())
#else
extern char **environ;
#define N2_BUILD_ENVIRON environ
#endif
#endif

namespace N2Engine::Editor
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        std::string Env(const char *name)
        {
            const char *value = std::getenv(name);
            return value != nullptr ? std::string(value) : std::string();
        }

        bool IsFile(const std::filesystem::path &path)
        {
            std::error_code error;
            return std::filesystem::is_regular_file(path, error);
        }

        std::filesystem::path FindOnPath(const std::string &name)
        {
            const std::string pathVariable = Env("PATH");
#ifdef _WIN32
            constexpr char Separator = ';';
            const std::string file = name + ".exe";
#else
            constexpr char Separator = ':';
            const std::string &file = name;
#endif
            std::istringstream stream(pathVariable);
            std::string entry;
            while (std::getline(stream, entry, Separator))
            {
                if (entry.empty())
                {
                    continue;
                }
                const std::filesystem::path candidate = std::filesystem::path(entry) / file;
                if (IsFile(candidate))
                {
                    return candidate;
                }
            }
            return {};
        }

        std::filesystem::path ExecutableFolder()
        {
#ifdef _WIN32
            wchar_t buffer[MAX_PATH * 4];
            const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
            if (length == 0 || length >= std::size(buffer))
            {
                return {};
            }
            return std::filesystem::path(std::wstring(buffer, length)).parent_path();
#elif defined(__APPLE__)
            char buffer[4096];
            uint32_t size = sizeof(buffer);
            if (_NSGetExecutablePath(buffer, &size) != 0)
            {
                return {};
            }
            std::error_code error;
            return std::filesystem::weakly_canonical(buffer, error).parent_path();
#else
            std::error_code error;
            return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
        }

        int64_t NowMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }

        /// One output line per entry, without its line ending
        void SplitLines(std::string &pending, const std::string &chunk, std::vector<std::string> &lines)
        {
            pending += chunk;
            std::size_t start = 0;
            for (;;)
            {
                const std::size_t end = pending.find('\n', start);
                if (end == std::string::npos)
                {
                    break;
                }
                std::string line = pending.substr(start, end - start);
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                lines.push_back(std::move(line));
                start = end + 1;
            }
            pending.erase(0, start);
        }

        bool ValidTargetName(const std::string &target)
        {
            if (target.empty() || target.size() > 64)
            {
                return false;
            }
            for (const char c : target)
            {
                const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
                if (!ok)
                {
                    return false;
                }
            }
            return target.front() != '-';
        }
    }

    // ==================== The gate ====================

    HostBuildGate DecideHostBuildGate(const HostBuildMode &mode)
    {
        if (mode.readOnly)
        {
            return HostBuildGate::ReadOnly;
        }
        if (!mode.allowBuilds)
        {
            return HostBuildGate::NotAllowed;
        }
        if (!mode.hasProject)
        {
            return HostBuildGate::NoProject;
        }
        if (!mode.toolingFound)
        {
            return HostBuildGate::NoTooling;
        }
        return HostBuildGate::Open;
    }

    std::string_view HostBuildGateName(const HostBuildGate gate)
    {
        switch (gate)
        {
        case HostBuildGate::Open:
            return "open";
        case HostBuildGate::ReadOnly:
            return "readOnly";
        case HostBuildGate::NotAllowed:
            return "notAllowed";
        case HostBuildGate::NoProject:
            return "noProject";
        case HostBuildGate::NoTooling:
            return "noTooling";
        }
        return "notAllowed";
    }

    std::string_view HostBuildGateReason(const HostBuildGate gate)
    {
        switch (gate)
        {
        case HostBuildGate::Open:
            return "";
        case HostBuildGate::ReadOnly:
            return "this host is read-only, so it builds nothing";
        case HostBuildGate::NotAllowed:
            return "this host was started without --allow-builds, so it builds nothing: whoever runs the host decides that";
        case HostBuildGate::NoProject:
            return "this host has no project, so there is nothing to build";
        case HostBuildGate::NoTooling:
            return "this host's machine has no Node or no n2build to run (set N2ENGINE_NODE and N2BUILD_PATH on the host)";
        }
        return "";
    }

    // ==================== Finding the tools ====================

    BuildTooling FindBuildTooling(const std::vector<std::filesystem::path> &searchFrom)
    {
        BuildTooling tooling;
        if (const std::string node = Env("N2ENGINE_NODE"); !node.empty())
        {
            if (!IsFile(node))
            {
                tooling.unavailable = "N2ENGINE_NODE names no file";
                return tooling;
            }
            tooling.node = node;
        }
        else
        {
            tooling.node = FindOnPath("node");
        }
        if (tooling.node.empty())
        {
            tooling.unavailable = "Node.js was not found (put node on PATH or set N2ENGINE_NODE): n2build runs on it";
            return tooling;
        }

        if (const std::string script = Env("N2BUILD_PATH"); !script.empty())
        {
            if (!IsFile(script))
            {
                tooling.unavailable = "N2BUILD_PATH names no file";
                return tooling;
            }
            tooling.script = script;
            return tooling;
        }
        const std::filesystem::path relative = std::filesystem::path("tools") / "n2build" / "n2build.mjs";
        std::vector<std::filesystem::path> roots = searchFrom;
        roots.push_back(ExecutableFolder());
        for (std::filesystem::path folder : roots)
        {
            std::error_code error;
            if (folder.empty())
            {
                continue;
            }
            folder = std::filesystem::absolute(folder, error);
            for (int up = 0; up < 10 && !folder.empty(); ++up)
            {
                if (IsFile(folder / relative))
                {
                    tooling.script = folder / relative;
                    return tooling;
                }
                const std::filesystem::path parent = folder.parent_path();
                if (parent == folder)
                {
                    break;
                }
                folder = parent;
            }
        }
        tooling.unavailable = "tools/n2build/n2build.mjs was not found near the host (set N2BUILD_PATH to it)";
        return tooling;
    }

    // ==================== The request ====================

    std::string ValidateBuildRequest(const BuildRequest &request)
    {
        if (!ValidTargetName(request.target))
        {
            return "The target is a name from n2build list: lower case letters, digits and '-', at most 64";
        }
        if (!request.config.empty() && request.config != "debug" && request.config != "release")
        {
            return "The configuration is empty, debug or release";
        }
        if (!request.archive.empty() && request.archive != "zip" && request.archive != "7z")
        {
            return "The archive is empty, zip or 7z";
        }
        if (request.serve && request.target != "web")
        {
            return "Only the web target can be served: the host has no display to run another target on";
        }
        if (request.serve && !request.archive.empty())
        {
            return "A served build makes no archive";
        }
        return {};
    }

    std::vector<std::string> BuildArguments(const BuildRequest &request, const std::filesystem::path &projectRoot,
                                            const bool allowPlugins)
    {
        std::vector<std::string> arguments{request.serve ? "run" : "build", "--target", request.target, "--project",
                                           projectRoot.string(), "--json"};
        if (request.serve)
        {
            // An ephemeral port on 127.0.0.1 (n2build binds nothing else); the result line says which
            arguments.push_back("--port");
            arguments.push_back("0");
        }
        if (!request.config.empty())
        {
            arguments.push_back("--config");
            arguments.push_back(request.config);
        }
        if (!request.archive.empty())
        {
            arguments.push_back("--archive");
            arguments.push_back(request.archive);
        }
        if (allowPlugins)
        {
            arguments.push_back("--allow-plugins");
        }
        return arguments;
    }

    // ==================== The log ====================

    void BuildLog::Append(std::string text)
    {
        if (text.size() > MaxLineBytes)
        {
            text.resize(MaxLineBytes);
        }
        const std::lock_guard lock(_mutex);
        _lines.push_back({_next++, std::move(text)});
        while (_lines.size() > MaxLines)
        {
            _lines.pop_front();
        }
    }

    void BuildLog::Clear()
    {
        const std::lock_guard lock(_mutex);
        _lines.clear();
        _next = 1;
    }

    uint32_t BuildLog::FirstSeq() const
    {
        const std::lock_guard lock(_mutex);
        return _lines.empty() ? _next : _lines.front().seq;
    }

    uint32_t BuildLog::NextSeq() const
    {
        const std::lock_guard lock(_mutex);
        return _next;
    }

    std::vector<BuildLog::Line> BuildLog::Since(const uint32_t afterSeq, const std::size_t maxLines) const
    {
        const std::lock_guard lock(_mutex);
        std::vector<Line> lines;
        for (const Line &line : _lines)
        {
            if (line.seq <= afterSeq)
            {
                continue;
            }
            if (lines.size() >= maxLines)
            {
                break;
            }
            lines.push_back(line);
        }
        return lines;
    }

    // ==================== The process tree ====================

#ifdef _WIN32

    struct ProcessTree::Impl
    {
        HANDLE job = nullptr;
        HANDLE process = nullptr;
        HANDLE readEnd = nullptr;
        std::mutex mutex;
        bool terminated = false;
    };

    namespace
    {
        std::wstring ToWide(const std::string &utf8)
        {
            if (utf8.empty())
            {
                return {};
            }
            const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size);
            return wide;
        }

        std::wstring QuoteArgument(const std::wstring &text)
        {
            if (!text.empty() && text.find_first_of(L" \t\"") == std::wstring::npos)
            {
                return text;
            }
            std::wstring out = L"\"";
            std::size_t backslashes = 0;
            for (const wchar_t c : text)
            {
                if (c == L'\\')
                {
                    ++backslashes;
                    continue;
                }
                if (c == L'"')
                {
                    out.append(backslashes * 2 + 1, L'\\');
                }
                else
                {
                    out.append(backslashes, L'\\');
                }
                backslashes = 0;
                out.push_back(c);
            }
            out.append(backslashes * 2, L'\\');
            out.push_back(L'"');
            return out;
        }
    }

    ProcessTree::ProcessTree(std::unique_ptr<Impl> impl) : _impl(std::move(impl)) {}

    ProcessTree::~ProcessTree()
    {
        if (!_impl)
        {
            return;
        }
        // Closing the job ends everything still in it (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)
        if (_impl->job != nullptr)
        {
            CloseHandle(_impl->job);
        }
        if (_impl->process != nullptr)
        {
            CloseHandle(_impl->process);
        }
        if (_impl->readEnd != nullptr)
        {
            CloseHandle(_impl->readEnd);
        }
    }

    std::unique_ptr<ProcessTree> ProcessTree::Start(const std::filesystem::path &program,
                                                    const std::vector<std::string> &arguments, std::string &error,
                                                    const ProcessTreeOptions &options)
    {
        if (!options.environment.empty())
        {
            error = "extra environment variables are not supported on Windows";
            return nullptr;
        }
        std::wstring commandLine = QuoteArgument(program.wstring());
        for (const std::string &argument : arguments)
        {
            commandLine += L' ';
            commandLine += QuoteArgument(ToWide(argument));
        }

        SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE readEnd = nullptr;
        HANDLE writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &inheritable, 0))
        {
            error = "the output pipe could not be made";
            return nullptr;
        }
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING,
                                   0, nullptr);
        if (input == INVALID_HANDLE_VALUE)
        {
            CloseHandle(readEnd);
            CloseHandle(writeEnd);
            error = "the null input could not be opened";
            return nullptr;
        }

        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job == nullptr)
        {
            CloseHandle(readEnd);
            CloseHandle(writeEnd);
            CloseHandle(input);
            error = "the job object could not be made";
            return nullptr;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

        // The child gets the two handles it needs and no other handle of this process (the editor's sockets included)
        SIZE_T attributeSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
        std::vector<uint8_t> attributeStorage(attributeSize);
        auto *attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize))
        {
            CloseHandle(readEnd);
            CloseHandle(writeEnd);
            CloseHandle(input);
            CloseHandle(job);
            error = "the process attributes could not be made";
            return nullptr;
        }
        HANDLE inherited[2] = {input, writeEnd};
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr,
                                  nullptr);

        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = input;
        startup.StartupInfo.hStdOutput = writeEnd;
        startup.StartupInfo.hStdError = writeEnd;
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION process{};
        const BOOL started = CreateProcessW(program.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                            nullptr, &startup.StartupInfo, &process);
        const DWORD startError = started ? 0 : GetLastError();
        DeleteProcThreadAttributeList(attributes);
        CloseHandle(writeEnd);
        CloseHandle(input);
        if (!started)
        {
            CloseHandle(readEnd);
            CloseHandle(job);
            error = std::format("the program could not be started (Windows error {})", startError);
            return nullptr;
        }
        // In the job before it runs a single instruction, so nothing it starts can be outside it
        if (!AssignProcessToJobObject(job, process.hProcess))
        {
            TerminateProcess(process.hProcess, 1);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            CloseHandle(readEnd);
            CloseHandle(job);
            error = "the process could not be put in its job object";
            return nullptr;
        }
        ResumeThread(process.hThread);
        CloseHandle(process.hThread);

        auto impl = std::make_unique<Impl>();
        impl->job = job;
        impl->process = process.hProcess;
        impl->readEnd = readEnd;
        return std::unique_ptr<ProcessTree>(new ProcessTree(std::move(impl)));
    }

    bool ProcessTree::Read(std::string &output, const std::chrono::milliseconds wait)
    {
        const auto deadline = Clock::now() + wait;
        char buffer[4096];
        for (;;)
        {
            DWORD available = 0;
            const BOOL peeked = PeekNamedPipe(_impl->readEnd, nullptr, 0, nullptr, &available, nullptr);
            if (peeked && available > 0)
            {
                DWORD got = 0;
                if (ReadFile(_impl->readEnd, buffer, std::min<DWORD>(available, sizeof(buffer)), &got, nullptr) && got > 0)
                {
                    output.append(buffer, got);
                    return true;
                }
                return false;
            }
            // The child is gone and the pipe is empty: everything it wrote has been read
            if (!peeked || WaitForSingleObject(_impl->process, 0) == WAIT_OBJECT_0)
            {
                DWORD left = 0;
                if (peeked && PeekNamedPipe(_impl->readEnd, nullptr, 0, nullptr, &left, nullptr) && left > 0)
                {
                    continue;
                }
                return false;
            }
            if (Clock::now() >= deadline)
            {
                return true;
            }
            Sleep(10);
        }
    }

    void ProcessTree::Terminate()
    {
        const std::lock_guard lock(_impl->mutex);
        if (_impl->terminated)
        {
            return;
        }
        _impl->terminated = true;
        TerminateJobObject(_impl->job, 1);
    }

    int ProcessTree::Wait()
    {
        WaitForSingleObject(_impl->process, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(_impl->process, &code);
        return static_cast<int>(code);
    }

#else

    struct ProcessTree::Impl
    {
        pid_t pid = 0;
        int readFd = -1;
        /// The writing end of the child's stdin, held open (ProcessTreeOptions::keepInputOpen); -1 without one
        int inputFd = -1;
        std::mutex mutex;
        bool reaped = false;
        bool terminated = false;
        bool killed = false;
        Clock::time_point terminatedAt;
        /// The exit code once reaped
        int exitCode = 1;
    };

    namespace
    {
        constexpr auto KillGrace = std::chrono::seconds(3);

        /// SIGKILL to the group once SIGTERM has had its grace; the caller holds the mutex and the process is not reaped
        void EscalateIfDue(const pid_t pid, const bool terminated, bool &killed, const Clock::time_point terminatedAt)
        {
            if (terminated && !killed && Clock::now() - terminatedAt >= KillGrace)
            {
                kill(-pid, SIGKILL);
                killed = true;
            }
        }
    }

    ProcessTree::ProcessTree(std::unique_ptr<Impl> impl) : _impl(std::move(impl)) {}

    ProcessTree::~ProcessTree()
    {
        if (!_impl)
        {
            return;
        }
        if (_impl->readFd >= 0)
        {
            close(_impl->readFd);
        }
        if (_impl->inputFd >= 0)
        {
            close(_impl->inputFd);
        }
        if (!_impl->reaped)
        {
            kill(-_impl->pid, SIGKILL);
            int status = 0;
            waitpid(_impl->pid, &status, 0);
        }
    }

    std::unique_ptr<ProcessTree> ProcessTree::Start(const std::filesystem::path &program,
                                                    const std::vector<std::string> &arguments, std::string &error,
                                                    const ProcessTreeOptions &options)
    {
        int pipeEnds[2];
        if (pipe(pipeEnds) != 0)
        {
            error = "the output pipe could not be made";
            return nullptr;
        }
        fcntl(pipeEnds[0], F_SETFD, FD_CLOEXEC);

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], 1);
        posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], 2);
        int inputEnds[2] = {-1, -1};
        if (options.keepInputOpen && pipe(inputEnds) == 0)
        {
            // The writing end is this process's alone: no other child may hold the pipe open
            fcntl(inputEnds[1], F_SETFD, FD_CLOEXEC);
            posix_spawn_file_actions_adddup2(&actions, inputEnds[0], 0);
            posix_spawn_file_actions_addclose(&actions, inputEnds[0]);
        }
        else
        {
            posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        }
        posix_spawn_file_actions_addclose(&actions, pipeEnds[1]);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
        // No descriptor of the host (its listening socket, its clients) is the child's
        posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif

        // Its own process group: Terminate ends the group, so n2build's CMake and compilers go with it
        posix_spawnattr_t attributes;
        posix_spawnattr_init(&attributes);
        short flags = POSIX_SPAWN_SETPGROUP;
#ifdef __APPLE__
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        posix_spawnattr_setflags(&attributes, flags);
        posix_spawnattr_setpgroup(&attributes, 0);

        std::vector<std::string> storage;
        storage.push_back(program.string());
        storage.insert(storage.end(), arguments.begin(), arguments.end());
        std::vector<char *> argv;
        for (std::string &text : storage)
        {
            argv.push_back(text.data());
        }
        argv.push_back(nullptr);

        std::vector<std::string> variables;
        for (char **entry = N2_BUILD_ENVIRON; entry != nullptr && *entry != nullptr; ++entry)
        {
            const std::string_view text = *entry;
            const std::string_view name = text.substr(0, text.find('='));
            if (std::ranges::none_of(options.environment, [name](const auto &added) { return added.first == name; }))
            {
                variables.emplace_back(text);
            }
        }
        for (const auto &[name, value] : options.environment)
        {
            variables.push_back(name + "=" + value);
        }
        std::vector<char *> envp;
        for (std::string &text : variables)
        {
            envp.push_back(text.data());
        }
        envp.push_back(nullptr);

        pid_t pid = 0;
        const int spawned = posix_spawn(&pid, storage[0].c_str(), &actions, &attributes, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attributes);
        close(pipeEnds[1]);
        if (inputEnds[0] >= 0)
        {
            close(inputEnds[0]);
        }
        if (spawned != 0)
        {
            if (inputEnds[1] >= 0)
            {
                close(inputEnds[1]);
            }
            close(pipeEnds[0]);
            error = std::format("the program could not be started ({})", std::system_category().message(spawned));
            return nullptr;
        }

        auto impl = std::make_unique<Impl>();
        impl->pid = pid;
        impl->readFd = pipeEnds[0];
        impl->inputFd = inputEnds[1];
        return std::unique_ptr<ProcessTree>(new ProcessTree(std::move(impl)));
    }

    bool ProcessTree::Read(std::string &output, const std::chrono::milliseconds wait)
    {
        const auto deadline = Clock::now() + wait;
        char buffer[4096];
        for (;;)
        {
            {
                const std::lock_guard lock(_impl->mutex);
                if (!_impl->reaped)
                {
                    EscalateIfDue(_impl->pid, _impl->terminated, _impl->killed, _impl->terminatedAt);
                }
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            pollfd watched{_impl->readFd, POLLIN, 0};
            const int ready = poll(&watched, 1, static_cast<int>(std::clamp<long long>(left, 0, 200)));
            if (ready < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                return false;
            }
            if (ready > 0)
            {
                const ssize_t got = read(_impl->readFd, buffer, sizeof(buffer));
                if (got > 0)
                {
                    output.append(buffer, static_cast<std::size_t>(got));
                    return true;
                }
                if (got < 0 && errno == EINTR)
                {
                    continue;
                }
                return false; // the child and everything it started closed their output
            }
            if (left <= 0)
            {
                return true;
            }
        }
    }

    void ProcessTree::Terminate()
    {
        const std::lock_guard lock(_impl->mutex);
        if (_impl->reaped || _impl->terminated)
        {
            return;
        }
        _impl->terminated = true;
        _impl->terminatedAt = Clock::now();
        kill(-_impl->pid, SIGTERM);
    }

    int ProcessTree::Wait()
    {
        for (;;)
        {
            {
                const std::lock_guard lock(_impl->mutex);
                if (_impl->reaped)
                {
                    break;
                }
                int status = 0;
                const pid_t done = waitpid(_impl->pid, &status, WNOHANG);
                if (done == _impl->pid || (done < 0 && errno != EINTR))
                {
                    _impl->reaped = true;
                    if (done == _impl->pid)
                    {
                        _impl->exitCode =
                            WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1);
                    }
                    // Whatever is left of the group (a grandchild that outlived n2build) goes too
                    kill(-_impl->pid, SIGKILL);
                    break;
                }
                EscalateIfDue(_impl->pid, _impl->terminated, _impl->killed, _impl->terminatedAt);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return _impl->exitCode;
    }

#endif

    // ==================== The runner ====================

    HostBuildRunner::HostBuildRunner(Config config) : _config(std::move(config)) {}

    HostBuildRunner::~HostBuildRunner()
    {
        Cancel();
        if (_worker.joinable())
        {
            _worker.join();
        }
    }

    BuildQueryResult HostBuildRunner::Query(std::vector<std::string> arguments, const std::chrono::milliseconds timeout)
    {
        BuildQueryResult result;
        std::vector<std::string> all = _config.prefix;
        all.insert(all.end(), std::make_move_iterator(arguments.begin()), std::make_move_iterator(arguments.end()));
        std::string error;
        const std::unique_ptr<ProcessTree> process = ProcessTree::Start(_config.program, all, error);
        if (!process)
        {
            result.error = error;
            return result;
        }

        constexpr std::size_t MaxOutput = 4 * 1024 * 1024;
        std::string output;
        const auto deadline = Clock::now() + timeout;
        bool timedOut = false;
        for (;;)
        {
            std::string chunk;
            const bool more = process->Read(chunk, std::chrono::milliseconds(100));
            if (output.size() < MaxOutput)
            {
                output += chunk;
            }
            if (!more)
            {
                break;
            }
            if (Clock::now() >= deadline)
            {
                timedOut = true;
                process->Terminate();
                break;
            }
        }
        const int exitCode = process->Wait();

        std::string pending;
        std::vector<std::string> lines;
        SplitLines(pending, output, lines);
        if (!pending.empty())
        {
            lines.push_back(pending);
        }
        for (const std::string &line : lines)
        {
            if (line.empty())
            {
                continue;
            }
            nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
            if (parsed.is_object())
            {
                result.events.push_back(std::move(parsed));
            }
            else
            {
                result.events.push_back({{"type", "log"}, {"line", line}});
            }
        }
        if (timedOut)
        {
            result.error = "n2build did not answer in time";
            return result;
        }
        // A doctor that finds a target not ready exits non-zero and still answers: the answer counts
        result.ok = exitCode == 0 || !result.events.empty();
        if (!result.ok)
        {
            result.error = std::format("n2build exited with code {} and said nothing", exitCode);
        }
        return result;
    }

    BuildQueryResult HostBuildRunner::List(const std::chrono::milliseconds timeout)
    {
        return Query({"list", "--json"}, timeout);
    }

    BuildQueryResult HostBuildRunner::Doctor(const std::string &target, const std::chrono::milliseconds timeout)
    {
        if (!ValidTargetName(target))
        {
            BuildQueryResult result;
            result.error = ValidateBuildRequest({target, ""});
            return result;
        }
        return Query({"doctor", "--target", target, "--project", _config.projectRoot.string(), "--json"}, timeout);
    }

    std::string HostBuildRunner::Start(const BuildRequest &request)
    {
        if (std::string problem = ValidateBuildRequest(request); !problem.empty())
        {
            return problem;
        }

        std::thread finished;
        uint32_t id = 0;
        {
            const std::lock_guard lock(_mutex);
            if (_status == "running")
            {
                return std::format("A build is already running ({}): wait for it or cancel it", _target);
            }
            // The last build's thread has ended its work (its status is final): take it to join it below
            finished = std::move(_worker);
            _status = "running";
            id = ++_id;
            _target = request.target;
            _config_name = request.config;
            _startedAtMs = NowMs();
            _endedAtMs = 0;
            _hasExitCode = false;
            _exitCode = 0;
            _error.clear();
            _archive.clear();
            _serve = request.serve;
            _servePort = 0;
            _cancelRequested = false;
            _process.reset();
            _log.Clear();
        }
        if (finished.joinable())
        {
            finished.join();
        }

        std::vector<std::string> arguments = _config.prefix;
        const std::vector<std::string> own = BuildArguments(request, _config.projectRoot, _config.allowPlugins);
        arguments.insert(arguments.end(), own.begin(), own.end());

        std::string error;
        std::shared_ptr<ProcessTree> process = ProcessTree::Start(_config.program, arguments, error);
        const std::lock_guard lock(_mutex);
        if (!process)
        {
            _status = "failed";
            _error = error;
            _endedAtMs = NowMs();
            return error;
        }
        _process = process;
        if (_cancelRequested)
        {
            // Cancel came between the state change and the process: it ends the moment it exists
            process->Terminate();
        }
        try
        {
            _worker = std::thread([this, id] { RunBuild(id); });
        }
        catch (const std::system_error &)
        {
            process->Terminate();
            _process.reset();
            _status = "failed";
            _error = "A thread could not be started for the build";
            _endedAtMs = NowMs();
            return _error;
        }
        return {};
    }

    uint16_t HostBuildRunner::ParseServedPort(const std::string &url)
    {
        constexpr std::string_view prefix = "http://127.0.0.1:";
        if (!url.starts_with(prefix))
        {
            return 0;
        }
        std::string_view rest = std::string_view(url).substr(prefix.size());
        if (rest.ends_with('/'))
        {
            rest.remove_suffix(1);
        }
        if (rest.empty() || rest.size() > 5)
        {
            return 0;
        }
        uint32_t port = 0;
        for (const char digit : rest)
        {
            if (digit < '0' || digit > '9')
            {
                return 0;
            }
            port = port * 10 + static_cast<uint32_t>(digit - '0');
        }
        return port >= 1 && port <= 65535 ? static_cast<uint16_t>(port) : 0;
    }

    void HostBuildRunner::NoteResultLine(const std::string &line)
    {
        // n2build's last line is {"type":"result","ok":true,"output":...,"archive":...}; only a successful one with an
        // archive is kept, and the path is checked again whenever it is read. A served build's result line is
        // {"type":"result","ok":true,"output":...,"url":"http://127.0.0.1:PORT/","serving":true}: only the port is kept, and
        // only for the loopback address
        if (line.empty() || line.front() != '{' ||
            (line.find("\"archive\"") == std::string::npos && line.find("\"serving\"") == std::string::npos))
        {
            return;
        }
        const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
        if (!parsed.is_object())
        {
            return;
        }
        const auto type = parsed.find("type");
        const auto ok = parsed.find("ok");
        const auto archive = parsed.find("archive");
        if (type == parsed.end() || !type->is_string() || type->get<std::string>() != "result" || ok == parsed.end() ||
            !ok->is_boolean() || !ok->get<bool>())
        {
            return;
        }
        if (archive != parsed.end() && archive->is_string())
        {
            const std::lock_guard lock(_mutex);
            _archive = archive->get<std::string>();
            return;
        }
        const auto serving = parsed.find("serving");
        const auto url = parsed.find("url");
        if (serving != parsed.end() && serving->is_boolean() && serving->get<bool>() && url != parsed.end() && url->is_string())
        {
            const uint16_t port = ParseServedPort(url->get<std::string>());
            const std::lock_guard lock(_mutex);
            // Only a build that was asked to serve (its process is still there) can have a port
            if (_status == "running" && _serve)
            {
                _servePort = port;
            }
        }
    }

    std::string HostBuildRunner::ReadArtifact(const uint32_t buildId, const uint32_t offset, const uint32_t maxBytes,
                                              BuildArtifactChunk &chunk) const
    {
        std::string archive;
        {
            const std::lock_guard lock(_mutex);
            if (_status != "succeeded" || _archive.empty())
            {
                return _status == "running" ? "The build is still running"
                                            : "The last build made no archive (ask for one with BuildStart's archive)";
            }
            if (buildId != 0 && buildId != _id)
            {
                return "That build is not the last one: the host holds only the archive of the newest build";
            }
            chunk.buildId = _id;
            archive = _archive;
        }

        namespace fs = std::filesystem;
        std::error_code error;
        const fs::path outRoot = fs::weakly_canonical(_config.projectRoot / ".n2" / "out", error);
        if (error)
        {
            return "The project's output folder is not readable";
        }
        const fs::path file = fs::weakly_canonical(fs::path(archive), error);
        if (error)
        {
            return "The archive is not readable";
        }
        const fs::path relative = file.lexically_relative(outRoot);
        if (relative.empty() || relative.native().starts_with(fs::path("..").native()) || relative.is_absolute())
        {
            return "The archive is outside the project's output folder: it is not served";
        }
        if (fs::is_symlink(fs::symlink_status(file, error)) || !fs::is_regular_file(file, error))
        {
            return "The archive is not a regular file";
        }
        const uintmax_t size = fs::file_size(file, error);
        if (error)
        {
            return "The archive is not readable";
        }
        if (size > std::numeric_limits<uint32_t>::max())
        {
            return "The archive is larger than 4 GiB: a chunk's offset cannot address it";
        }
        chunk.name = file.filename().string();
        chunk.size = size;
        chunk.data.clear();
        if (offset > size)
        {
            return "The offset is past the end of the archive";
        }
        const uint64_t wanted = std::min<uint64_t>({static_cast<uint64_t>(maxBytes), static_cast<uint64_t>(MaxArtifactChunk),
                                                    size - offset});
        if (wanted == 0)
        {
            return {};
        }
        std::ifstream in(file, std::ios::binary);
        if (!in)
        {
            return "The archive could not be opened";
        }
        in.seekg(static_cast<std::streamoff>(offset));
        chunk.data.resize(static_cast<std::size_t>(wanted));
        in.read(reinterpret_cast<char *>(chunk.data.data()), static_cast<std::streamsize>(wanted));
        chunk.data.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
        return {};
    }

    namespace
    {
        /// The sum of the sizes of the files in a folder, symbolic links not followed, giving up (a partial sum) after a
        /// bound of entries so a huge tree cannot hold the host's session thread
        uint64_t FolderSize(const std::filesystem::path &folder)
        {
            namespace fs = std::filesystem;
            constexpr std::size_t MaxVisited = 200000;
            std::error_code error;
            uint64_t total = 0;
            std::size_t visited = 0;
            fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error);
            const fs::recursive_directory_iterator end;
            for (; !error && it != end && visited < MaxVisited; it.increment(error), ++visited)
            {
                std::error_code entryError;
                const fs::file_status status = it->symlink_status(entryError);
                if (!entryError && fs::is_regular_file(status))
                {
                    const uintmax_t size = it->file_size(entryError);
                    if (!entryError)
                    {
                        total += size;
                    }
                }
            }
            return total;
        }

        BuildFileEntry DescribeBuildFile(const std::filesystem::directory_entry &entry, const std::string &group)
        {
            namespace fs = std::filesystem;
            BuildFileEntry file;
            file.path = entry.path();
            file.name = entry.path().filename().string();
            file.group = group;
            file.id = group.empty() ? file.name : group + "/" + file.name;
            std::error_code error;
            const fs::file_status status = entry.symlink_status(error);
            if (fs::is_symlink(status))
            {
                file.kind = "link";
            }
            else if (fs::is_directory(status))
            {
                file.kind = "package";
                file.size = FolderSize(entry.path());
            }
            else
            {
                std::string extension = entry.path().extension().string();
                std::ranges::transform(extension, extension.begin(),
                                       [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
                file.kind = (extension == ".zip" || extension == ".7z") ? "archive" : "file";
                const uintmax_t size = entry.file_size(error);
                file.size = error ? 0 : size;
            }
            std::error_code timeError;
            const fs::file_time_type written = fs::last_write_time(entry.path(), timeError);
            if (!timeError)
            {
                // file_time_type's clock has no portable conversion to the system clock before C++20's clock_cast everywhere
                const auto asSystem = std::chrono::time_point_cast<std::chrono::milliseconds>(
                    written - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
                file.modifiedMs = asSystem.time_since_epoch().count();
            }
            return file;
        }
    } // namespace

    std::string HostBuildRunner::ListFiles(std::vector<BuildFileEntry> &files) const
    {
        namespace fs = std::filesystem;
        files.clear();
        std::string current;
        {
            const std::lock_guard lock(_mutex);
            current = _archive;
        }
        std::error_code error;
        const fs::path outRoot = fs::weakly_canonical(_config.projectRoot / ".n2" / "out", error);
        if (error || !fs::is_directory(outRoot, error))
        {
            return {}; // nothing built yet
        }
        error.clear();
        const fs::path currentCanonical = current.empty() ? fs::path{} : fs::weakly_canonical(fs::path(current), error);
        error.clear();
        const auto add = [&](const fs::directory_entry &entry, const std::string &group)
        {
            if (files.size() >= MaxListedFiles)
            {
                return;
            }
            BuildFileEntry file = DescribeBuildFile(entry, group);
            if (!currentCanonical.empty() && file.kind == "archive")
            {
                std::error_code same;
                file.current = fs::weakly_canonical(file.path, same) == currentCanonical && !same;
            }
            files.push_back(std::move(file));
        };
        for (const fs::directory_entry &top :
             fs::directory_iterator(outRoot, fs::directory_options::skip_permission_denied, error))
        {
            std::error_code topError;
            if (fs::is_directory(top.symlink_status(topError)))
            {
                const std::string group = top.path().filename().string();
                std::error_code innerError;
                for (const fs::directory_entry &inner :
                     fs::directory_iterator(top.path(), fs::directory_options::skip_permission_denied, innerError))
                {
                    add(inner, group);
                }
            }
            else
            {
                add(top, "");
            }
        }
        if (error)
        {
            return "The project's output folder could not be read";
        }
        std::ranges::sort(files, [](const BuildFileEntry &a, const BuildFileEntry &b)
                          { return a.modifiedMs != b.modifiedMs ? a.modifiedMs > b.modifiedMs : a.id < b.id; });
        return {};
    }

    std::string HostBuildRunner::DeleteFiles(const std::vector<std::string> &ids, std::vector<std::string> &deleted,
                                             std::vector<std::pair<std::string, std::string>> &failed)
    {
        namespace fs = std::filesystem;
        deleted.clear();
        failed.clear();
        {
            const std::lock_guard lock(_mutex);
            if (_status == "running")
            {
                return "A build is running: nothing is deleted while one runs";
            }
        }
        if (ids.size() > MaxDeleteIds)
        {
            return std::format("At most {} files are deleted in one request", MaxDeleteIds);
        }
        std::vector<BuildFileEntry> listed;
        if (std::string error = ListFiles(listed); !error.empty())
        {
            return error;
        }
        for (const std::string &id : ids)
        {
            if (std::ranges::find(deleted, id) != deleted.end())
            {
                continue; // named twice
            }
            const auto found = std::ranges::find_if(listed, [&](const BuildFileEntry &f) { return f.id == id; });
            if (found == listed.end())
            {
                failed.emplace_back(id, "Not a build file (it may be gone already)");
                continue;
            }
            std::error_code error;
            // The path is the one the listing found: a folder goes with its contents (links inside are removed, not
            // followed), a link or a file goes alone
            if (found->kind == "package")
            {
                fs::remove_all(found->path, error);
            }
            else
            {
                fs::remove(found->path, error);
            }
            if (error)
            {
                failed.emplace_back(id, "The system would not remove it: " + error.message());
            }
            else
            {
                deleted.push_back(id);
            }
        }
        return {};
    }

    void HostBuildRunner::RunBuild(const uint32_t)
    {
        std::shared_ptr<ProcessTree> process;
        {
            const std::lock_guard lock(_mutex);
            process = _process;
        }
        std::string pending;
        std::vector<std::string> lines;
        for (;;)
        {
            std::string chunk;
            const bool more = process->Read(chunk, std::chrono::milliseconds(200));
            lines.clear();
            SplitLines(pending, chunk, lines);
            for (std::string &line : lines)
            {
                NoteResultLine(line);
                _log.Append(std::move(line));
            }
            if (!more)
            {
                break;
            }
        }
        if (!pending.empty())
        {
            NoteResultLine(pending);
            _log.Append(pending);
        }
        const int exitCode = process->Wait();

        const std::lock_guard lock(_mutex);
        _endedAtMs = NowMs();
        _hasExitCode = true;
        _exitCode = exitCode;
        _status = _cancelRequested ? "cancelled" : (exitCode == 0 ? "succeeded" : "failed");
        _servePort = 0;
        _process.reset();
    }

    void HostBuildRunner::Cancel()
    {
        const std::lock_guard lock(_mutex);
        if (_status != "running")
        {
            return;
        }
        _cancelRequested = true;
        if (_process)
        {
            _process->Terminate();
        }
    }

    void HostBuildRunner::CancelServing()
    {
        const std::lock_guard lock(_mutex);
        if (_status != "running" || _servePort == 0)
        {
            return;
        }
        _cancelRequested = true;
        if (_process)
        {
            _process->Terminate();
        }
    }

    uint16_t HostBuildRunner::ServedPort() const
    {
        const std::lock_guard lock(_mutex);
        return _status == "running" ? _servePort : 0;
    }

    std::string HostBuildRunner::Status() const
    {
        const std::lock_guard lock(_mutex);
        return _status;
    }

    nlohmann::json HostBuildRunner::State(const uint32_t afterSeq) const
    {
        nlohmann::json state;
        {
            const std::lock_guard lock(_mutex);
            state = {{"id", _id}, {"status", _status}, {"target", _target}, {"config", _config_name},
                     {"startedAtMs", _startedAtMs}};
            if (_status != "running" && _status != "idle")
            {
                state["endedAtMs"] = _endedAtMs;
            }
            if (_hasExitCode && _status != "running")
            {
                state["exitCode"] = _exitCode;
            }
            if (!_error.empty())
            {
                state["error"] = _error;
            }
            if (_status == "running" && _servePort != 0)
            {
                state["serving"] = true;
                state["servePort"] = _servePort;
            }
        }
        nlohmann::json lines = nlohmann::json::array();
        for (const BuildLog::Line &line : _log.Since(afterSeq, MaxLinesPerReply))
        {
            lines.push_back({{"seq", line.seq}, {"text", line.text}});
        }
        state["firstSeq"] = _log.FirstSeq();
        state["nextSeq"] = _log.NextSeq();
        state["lines"] = std::move(lines);
        return state;
    }
}

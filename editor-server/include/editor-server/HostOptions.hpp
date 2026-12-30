#pragma once

#include <atomic>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <math/UUID.hpp>

#include "editor-server/TokenTable.hpp"
#include "engine/Logger.hpp"

namespace N2Engine::Editor
{
    /// The renderer --renderer chooses
    enum class HostRenderer
    {
        /// A hidden GLFW window with an OpenGL context (the default); fails on a machine without a GPU
        OpenGL,
        /// The CPU renderer with no window at all (Window::UsesNoWindow), so frames render anywhere
        Software,
        /// Vulkan with no window (Window::UsesNoWindow): needs a Vulkan driver, not a display. Fails in a build without
        /// the Vulkan renderer
        Vulkan,
    };

    /// N2EditorHost's command line, parsed. Kept in the library (not Main.cpp) so it can be unit tested.
    struct HostOptions
    {
        static constexpr int DefaultPort = 9999;
        /// EditorServer::DefaultIdleTimeout / DefaultWriteTimeout in seconds, spelled out like bindAddress;
        /// HostOptionsTest.NoArgumentsGiveTheDefaults pins them equal
        static constexpr int DefaultIdleTimeoutSeconds = 300;
        static constexpr int DefaultWriteTimeoutSeconds = 30;
        /// The largest value --idle-timeout, --write-timeout (seconds) and --max-session (minutes) take: a day, an hour
        /// and a year. A bigger number is a typo for "never", which --idle-timeout 0 and --max-session 0 already say.
        static constexpr int MaxIdleTimeoutSeconds = 24 * 60 * 60;
        static constexpr int MaxWriteTimeoutSeconds = 60 * 60;
        static constexpr int MaxSessionMinutesLimit = 365 * 24 * 60;
        /// EditorServer::DefaultPreAuthSlots / MaxPreAuthSlots, spelled out like the timeouts above; HostOptionsTest pins
        /// them equal
        static constexpr int DefaultPreAuthSlots = 4;
        static constexpr int MaxPreAuthSlots = 16;

        /// 0 lets the OS pick a free port; the ready line reports the one it picked
        int port = DefaultPort;
        /// EditorServer::DefaultBindAddress, spelled out to keep EditorServer.hpp out of this header;
        /// HostOptionsTest.NoArgumentsGiveTheDefaults pins the two equal
        std::string bindAddress = "127.0.0.1";
        /// Empty: no project, so no ResourceLoader/ResourceUUID (asset references don't resolve)
        std::string projectPath;
        HostRenderer renderer = HostRenderer::OpenGL;
        /// The environment variable holding the access token (ReadAccessToken), so the token itself never appears on
        /// a command line. Empty: the host has no access token, and Hello is optional.
        std::string tokenEnv;
        /// --tokens-file: a JSON file of per-user tokens (TokenTable; EditorServer::SetTokensFile): every connection
        /// must send Hello with a user's token and gets that user's role. Needs a host built with N2ENGINE_EDITOR_TLS
        /// (RunHost refuses it otherwise, for the SHA-256 of the hashes). Can't be combined with tokenEnv. Empty: none.
        std::string tokensFile;
        /// --new-token <user> <role>: make a token for this user (RunNewToken), print it and the entry to add to the
        /// tokens file, and exit; the host isn't started. Empty user: not asked for.
        std::string newTokenUser;
        TokenRole newTokenRole = TokenRole::Viewer;
        /// Stop once a client's session ends (EditorServer::SetStopOnDisconnect), so a host whose launcher has gone
        /// doesn't keep running
        bool exitOnDisconnect = false;
        /// Stop when stdin reaches end of file or fails to read (StartStdinEofWatcher): a launcher that dies before its
        /// client's first Hello leaves nothing else to end the host, but its stdin pipe closes. Opt-in, since a
        /// launcher that closes or doesn't provide stdin would otherwise kill the host at once.
        bool exitOnStdinEof = false;
        /// --tls: serve TLS on the editor port (EditorServer::EnableTls) with a self-signed certificate the host keeps in
        /// the user's data folder, and print its SHA-256 fingerprint in the ready line for the client to pin. Needs a
        /// host built with N2ENGINE_EDITOR_TLS (RunHost refuses it otherwise). It applies to this one process: a play
        /// host a launcher starts (--play) is a separate process and stays plaintext on loopback.
        bool tls = false;
        /// --insecure-bind: accept a non-loopback --bind without a token and --tls. Without it ParseHostArguments
        /// refuses such a bind when the host would serve (S3, audit F5); with it the host starts and logs the old
        /// warnings, which still describe the risk.
        bool insecureBind = false;
        /// --read-only: the host answers every command that isn't a read (EditorServer::IsReadCommand; Shutdown included)
        /// with the readOnly error, and keeps serving. Works with or without --token-env.
        bool readOnly = false;
        /// --editor-extensions: load the project's Lua editor extensions (<project>/editor/**/*.lua; EditorServer::
        /// EnableEditorExtensions) and answer ListEditorExtensions, GetEditorUi and ReloadEditorExtensions from them.
        /// OFF by default on every host: running project code on the host is a decision of whoever starts it, never of
        /// a project. ParseHostArguments refuses it with --play (a play host never loads extensions) and with a
        /// non-loopback --bind unless --tokens-file is given (so roles exist). Allowed with --read-only.
        bool editorExtensions = false;
        /// --editor-extensions-watch: poll the project's editor/ folder (about once a second) and reload only the extension
        /// file that changed (EditorServer::SetEditorExtensionsWatching, ExtensionHost::ReloadChanged). OFF by default, and
        /// meaningful only with --editor-extensions: ParseHostArguments refuses it without.
        bool editorExtensionsWatch = false;
        /// --allow-plugins: load the project's native plugins (project.n2proj build.plugins, from
        /// <project>/plugins/<name>/bin/<system>-<arch>/; LoadHostPlugins). OFF by default on every host: a plugin is native
        /// code in the host's process, so running it is a decision of whoever starts the host, never of a project or a
        /// client. A host that edits and a play host (--play) load them alike (an editor passes the flag to both); a host
        /// that edits runs no script, so it only has them registered (their components' types, from stage P4) and calls
        /// none of their Lua functions. A --read-only host loads none with or without it. Allowed with every other option
        /// and any --bind.
        bool allowPlugins = false;
        /// --allow-builds: let an admin build the project on this host's machine (BuildList, BuildDoctor, BuildStart,
        /// BuildCancel and GetBuildState, since 1.38.0): the host runs n2build, which runs CMake, a compiler and the build
        /// scripts of the project's native plugins. OFF by default on every host, and a decision of whoever starts the host,
        /// never of a project or a client. A --read-only host never builds, with or without it; a host with no --project has
        /// nothing to build, and a play host (--play) builds nothing. Allowed with every other option and any --bind.
        bool allowBuilds = false;
        /// --allow-plugin-changes (since 1.53.0): let an admin add, update and remove the project's native plugins on this host,
        /// from the plugin repository of the host (PluginStoreStart). OFF by default, and a decision of whoever starts the
        /// host. It grants nothing else: building needs --allow-builds, and loading --allow-plugins. A --read-only host and a
        /// play host change none, with or without it.
        bool allowPluginChanges = false;
        /// --build-owner USER (since 1.39.0): the one token user who may run the build commands, and change the plugins. Any other user, an admin
        /// included, is refused them with the forbidden code. Empty (the default): every admin may build. The owner is
        /// whoever starts the host (over SSH, say): the host serves one session at a time, so a build request cannot wait
        /// for the owner to approve it, and the decision is made here, at start. Needs --allow-builds or --allow-plugin-changes, and --tokens-file
        /// (a host with no tokens file has no user names).
        std::string buildOwner;
        /// --no-rate-limit: turns off the failed-Hello rate limiting (EditorServer::SetRateLimiting) that a host with
        /// an access token has by default; for test rigs that fail Hellos on purpose. It changes nothing on a host
        /// without a token, which has no failed Hellos to count.
        bool noRateLimit = false;
        /// --idle-timeout <seconds>: close a connection that has sent no request for this long once it is a session
        /// (EditorServer::SetIdleTimeout). 0 turns it off, for test rigs and debugging.
        int idleTimeoutSeconds = DefaultIdleTimeoutSeconds;
        /// --write-timeout <seconds>: close a connection whose response makes no write progress for this long
        /// (EditorServer::SetWriteTimeout); at least 1
        int writeTimeoutSeconds = DefaultWriteTimeoutSeconds;
        /// --max-session <minutes>: close a session older than this (EditorServer::SetMaxSessionAge). 0, the default, is off.
        int maxSessionMinutes = 0;
        /// --preauth-slots <n>: how many connections may be in their TLS handshake and Hello at once, and how many pre-auth
        /// worker threads there are (EditorServer::SetPreAuthSlots); 1 to 16. Default 4. The authenticated session has its
        /// own thread, so these bound only what an unauthenticated peer can occupy.
        int preAuthSlots = DefaultPreAuthSlots;
        /// --log-level <info|warn|error>: the least severe level the host's log sink (LogSink; stderr, and --log-file) writes.
        /// Info by default. The Logger has no Debug level, and polled commands never log, so Info is quiet while idle.
        Logger::LogLevel logLevel = Logger::LogLevel::Info;
        /// --log-file <path>: also append the sink's lines to this file (OpenLogFileOutput; created 0600 on POSIX). RunHost
        /// refuses a path it can't open before the engine starts. Empty: stderr only.
        std::string logFile;
        bool showHelp = false;

        /// --play <file>: start as a play host (#82, E9): instead of the startup scene, load the scene snapshot in this
        /// file (what WritePlaySnapshot writes, or a res:// .scene path inside the project's assets), run it as a game
        /// (EditorServer::EnterPlayMode, then RunPlayFrame in the host's loop) and serve SetPaused, Step, SendInput and
        /// RenderFrame for it. A launcher passes the edit host's --project and --renderer. Empty: an ordinary host.
        std::string playScene;

        /// --stream-token-env <variable>, with --play: Remote Play (PlayStream.hpp): the host also draws the game at a
        /// paced rate and serves it, encoded, on a loopback port of its own to the one viewer that sends the token this
        /// environment variable holds (read and removed as --token-env's is). Needs a host built with
        /// N2ENGINE_REMOTE_PLAY (RunHost refuses it otherwise). Empty: no stream.
        std::string streamTokenEnv;
        /// --stream-port: the stream's port on 127.0.0.1; 0, the default, takes any free one (the ready line says which)
        int streamPort = 0;
        /// --stream-codec: "vp9" (the default), "h264" or "av1"
        std::string streamCodec = "vp9";
        /// --stream-size <width>x<height>: even numbers from 16 to 4096
        int streamWidth = 960;
        int streamHeight = 540;
        /// --stream-fps: 1 to 60
        int streamFps = 30;
        /// --stream-bitrate: the video's target in kbit/s, 100 to 50000
        int streamBitrateKbps = 3000;

        /// --create: make this folder a project (IO::CreateProject), print the created line, and exit; the engine
        /// isn't started. Empty: open --project (or none) as usual.
        std::string createPath;
        /// --networked, with --create: the project is for a networked game, so its file gets build.strictFp true
        bool projectNetworked = false;
        /// --name, with --create: the new project's name (empty: the folder's name)
        std::string projectName;
        /// --project-id <uuid>, with --create: the new project's id (nullopt: a random one, or see projectIdFromPath)
        std::optional<Math::UUID> projectId;
        /// --project-id from-path, with --create: the id is the namespace the folder's asset UUIDs had before projects
        /// had ids (ResourceUUID::NamespaceForProjectDir), so adopting a folder keeps every UUID it has
        bool projectIdFromPath = false;
    };

    /// The value of --project-id that asks for ResourceUUID::NamespaceForProjectDir of the --create folder
    inline constexpr std::string_view ProjectIdFromPath = "from-path";

    /// N2EditorHost --create's exit code when the folder already has a project.n2proj (nothing is written). 0 is
    /// success and 1 any other failure.
    inline constexpr int ExitCodeAlreadyAProject = 2;

    /// Starts the line N2EditorHost --create prints to stdout once the project exists
    inline constexpr std::string_view CreatedLinePrefix = "N2EditorHost created";

    /// The created line, without the newline: "N2EditorHost created projectId=<uuid> startupScene=<res path>". As
    /// with the ready line, a launcher matches the prefix, then space-separated key=value fields (values never hold a
    /// space), ignoring keys it doesn't know; projectId is always present, startupScene when the project has one.
    [[nodiscard]] std::string FormatCreatedLine(const Math::UUID &projectId, std::string_view startupScene);

    /// A decimal port in [0, 65535], nothing else (no sign, whitespace or trailing text). 0 means "any free
    /// port" (EditorServer::Start(0)).
    [[nodiscard]] std::optional<int> ParsePort(std::string_view text);

    /// A whole number in [min, max] written in decimal digits only (no sign, whitespace, exponent or trailing text)
    [[nodiscard]] std::optional<int> ParseWholeNumber(std::string_view text, int min, int max);

    /// True for a dotted-quad IPv4 address in 127.0.0.0/8 (four decimal fields of 1 to 3 digits, no leading zero,
    /// each at most 255, nothing else). Anything that does not parse is false (so it counts as non-loopback): the
    /// server's inet_pton rejects whatever this rejects and more, and "localhost", an empty string, IPv6 and
    /// trailing text are all false.
    [[nodiscard]] bool IsLoopbackBindAddress(std::string_view text);

    /// "opengl" or "software" (exactly; no other spelling)
    [[nodiscard]] std::optional<HostRenderer> ParseRenderer(std::string_view text);

    /// The arguments after the program name. -h/--help anywhere wins: the result is the defaults with showHelp
    /// set, whatever else is there. Otherwise an option missing its value (none follows, or the next argument
    /// starts with "--"), an invalid port, renderer or --project-id, --create together with --project, --name or
    /// --project-id without --create, --tokens-file together with --token-env, and --new-token with an invalid user
    /// or role (it takes two values) are errors (the message names the option); unknown arguments are ignored.
    /// A host that would serve (not --create, --new-token or --help) with a non-loopback --bind (IsLoopbackBindAddress)
    /// is an error unless it has a token (--token-env or --tokens-file) and --tls, or --insecure-bind is given.
    [[nodiscard]] std::expected<HostOptions, std::string> ParseHostArguments(const std::vector<std::string> &args);

    /// Reads up to `size` bytes into `buffer`; returns the count read, 0 at end of file, and a negative number on error
    using StdinReader = std::function<std::ptrdiff_t(char *buffer, std::size_t size)>;

    /// --exit-on-stdin-eof's loop: reads with `readSome` and discards what it gets, until it reports end of file (0) or
    /// an error (negative), then returns
    void DrainUntilEof(const StdinReader &readSome);

    /**
     * --exit-on-stdin-eof: starts a detached thread that drains this process's stdin (DrainUntilEof over a raw
     * ReadFile/read on the OS handle, never the CRT's stdin, so the exit of the process can't wait on its lock) and, at
     * end of file or on any read error (a closed or invalid stdin included), sets the returned flag. The caller
     * polls the flag in its main loop. The thread is detached because a read on a pipe that stays open can't be
     * interrupted; it only holds the flag, so it is harmless once the host has returned, and ends with the process.
     *
     * The watcher starts once per process (a later call returns the same flag, already true if stdin has closed): the
     * flag hands stdin to the host for the life of the process, and whatever stdin held is discarded. Give it a pipe or
     * a file, not a terminal: a POSIX background process reading its terminal gets SIGTTIN, and a Windows console
     * discards the lines typed into it (Ctrl+Z then Enter is its end of file).
     */
    [[nodiscard]] std::shared_ptr<std::atomic<bool>> StartStdinEofWatcher();

    /// N2EditorHost's usage text (what --help prints), one option per line
    [[nodiscard]] std::string_view HostUsage();

    /**
     * --token-env: the access token held by the environment variable `variable`, which is then removed from this
     * process's environment, so nothing the host later runs or starts can read it. An error (naming the variable,
     * never the value) when the name is empty or contains '=', when the variable isn't set, or when it is empty: a
     * launcher that asked for a token must not get a host that silently has none.
     */
    [[nodiscard]] std::expected<std::string, std::string> ReadAccessToken(const std::string &variable);

    /// Starts the line N2EditorHost prints to stdout once the server is listening
    inline constexpr std::string_view ReadyLinePrefix = "N2EditorHost ready";

    /// The ready line, without the newline: "N2EditorHost ready port=<port>". Launchers match a whole line
    /// starting with ReadyLinePrefix followed by space-separated key=value fields; port is always present and
    /// later fields may be appended, so a parser must ignore keys it doesn't know. With a TLS fingerprint (the host
    /// was started with --tls) the line is "N2EditorHost ready port=<port> tls=1 fingerprint=<64 lowercase hex digits,
    /// no colons>": the SHA-256 of the certificate, which the client pins. Without one, the line is as before.
    /// A host with a Remote Play stream appends " stream=<port>", the stream's port on 127.0.0.1.
    [[nodiscard]] std::string FormatReadyLine(int port, std::string_view tlsFingerprint = {}, int streamPort = 0);
}

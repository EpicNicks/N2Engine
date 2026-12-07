#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace N2Engine::Editor
{
    class ProcessTree;

    /// What a client chooses about the stream (RemotePlayStart, since 1.44.0)
    struct RemotePlaySettings
    {
        std::string codec = "vp9"; // "vp9", "h264" or "av1"
        uint32_t width = 960;      // even, 16 to 4096
        uint32_t height = 540;     // even, 16 to 4096
        uint32_t fps = 30;         // 1 to 60
        uint32_t bitrateKbps = 3000; // 100 to 50000
    };

    /// Why the settings are refused, or empty: the limits of the play host's --stream-* options
    [[nodiscard]] std::string CheckRemotePlaySettings(const RemotePlaySettings &settings);

    /**
     * Remote Play on the host that edits (protocol 1.44.0, frontend #105): one play child at a time, this program again with
     * --play on a snapshot and --stream-token-env (PlayStream.hpp), drawn with Vulkan, or with the software renderer when
     * a child with Vulkan does not get as far as its ready line. The child gets a new token for its stream, which the
     * client is told, and another for its editor port, which nobody is. It ends on Stop, when its viewer leaves, and when
     * this process dies (its stdin closes). A thread of its own starts it and reads its output, so no caller waits for an
     * engine to start. Thread-safe.
     */
    class HostRemotePlay
    {
    public:
        struct Config
        {
            std::filesystem::path program; // this host's own executable
            std::filesystem::path projectRoot;
            bool allowPlugins = false;
            /// How long a child has to print its ready line
            std::chrono::milliseconds readyTimeout{60000};
        };

        explicit HostRemotePlay(Config config);
        ~HostRemotePlay();
        HostRemotePlay(const HostRemotePlay &) = delete;
        HostRemotePlay &operator=(const HostRemotePlay &) = delete;

        /// Starts a play of `snapshot`. Empty when it began (State says "starting"), else why not
        [[nodiscard]] std::string Start(const RemotePlaySettings &settings, const std::filesystem::path &snapshot);
        /// Ends the child; safe when there is none, and returns without waiting for it
        void Stop();
        /// The running child's stream port on 127.0.0.1, or 0
        [[nodiscard]] uint16_t StreamPort() const;
        /**
         * {"status": "idle" | "starting" | "running" | "ended" | "failed", "id"}, and once one was started "codec",
         * "width", "height", "fps", "bitrateKbps", "renderer"; "port" and "token" while running; "note" (why it draws in
         * software); "error" (why it failed or ended by itself)
         */
        [[nodiscard]] nlohmann::json State() const;

    private:
        void Run(RemotePlaySettings settings, std::filesystem::path snapshot, std::string streamToken,
                 std::string editorToken);

        Config _config;
        mutable std::mutex _mutex;
        std::thread _thread;
        ProcessTree *_child = nullptr; // the thread's, while it runs
        bool _stopRequested = false;
        uint32_t _id = 0;
        std::string _status = "idle";
        RemotePlaySettings _settings;
        std::string _renderer;
        std::string _token;
        std::string _note;
        std::string _error;
        uint16_t _port = 0;
    };
}

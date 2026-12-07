#include "editor-server/HostRemotePlay.hpp"

#include <array>
#include <charconv>
#include <deque>
#include <format>
#include <string_view>
#include <utility>

#include "editor-server/HostBuild.hpp"
#include "editor-server/HostOptions.hpp"
#include "engine/security/Crypto.hpp"

namespace N2Engine::Editor
{
    namespace
    {
        constexpr const char *StreamTokenVariable = "N2_PLAY_STREAM_TOKEN";
        constexpr const char *EditorTokenVariable = "N2_PLAY_EDITOR_TOKEN";

        /// 32 random bytes in hex, or empty when the generator fails
        std::string NewPlayToken()
        {
            std::array<std::uint8_t, 32> bytes{};
            if (!Security::InitializeCrypto() || !Security::RandomBytes(bytes))
            {
                return {};
            }
            std::string token;
            for (const std::uint8_t byte : bytes)
            {
                token += std::format("{:02x}", byte);
            }
            return token;
        }

        /// The stream= field of a ready line, or 0
        uint16_t ReadyStreamPort(const std::string_view line)
        {
            if (!line.starts_with(ReadyLinePrefix))
            {
                return 0;
            }
            const std::size_t at = line.find(" stream=");
            if (at == std::string_view::npos)
            {
                return 0;
            }
            const std::string_view rest = line.substr(at + 8);
            const std::optional<int> port = ParsePort(rest.substr(0, rest.find(' ')));
            return port ? static_cast<uint16_t>(*port) : uint16_t{0};
        }
    }

    std::string CheckRemotePlaySettings(const RemotePlaySettings &settings)
    {
        if (settings.codec != "vp9" && settings.codec != "h264" && settings.codec != "av1")
        {
            return "The codec must be vp9, h264 or av1";
        }
        const auto badSide = [](const uint32_t side) { return side < 16 || side > 4096 || side % 2 != 0; };
        if (badSide(settings.width) || badSide(settings.height))
        {
            return "The size must be even numbers from 16 to 4096";
        }
        if (settings.fps < 1 || settings.fps > 60)
        {
            return "The frame rate must be 1 to 60";
        }
        if (settings.bitrateKbps < 100 || settings.bitrateKbps > 50000)
        {
            return "The bit rate must be 100 to 50000 kbit/s";
        }
        return {};
    }

    HostRemotePlay::HostRemotePlay(Config config) : _config(std::move(config)) {}

    HostRemotePlay::~HostRemotePlay()
    {
        Stop();
        if (_thread.joinable())
        {
            _thread.join();
        }
    }

    std::string HostRemotePlay::Start(const RemotePlaySettings &settings, const std::filesystem::path &snapshot)
    {
        if (std::string error = CheckRemotePlaySettings(settings); !error.empty())
        {
            return error;
        }
        {
            const std::lock_guard lock(_mutex);
            if (_status == "starting" || _status == "running")
            {
                return "A remote play is running already: stop it first";
            }
        }
        // A stopped play's thread may still be waiting for its child to go
        if (_thread.joinable())
        {
            _thread.join();
        }
        std::string streamToken = NewPlayToken();
        std::string editorToken = NewPlayToken();
        if (streamToken.empty() || editorToken.empty())
        {
            return "Couldn't make a token for the play";
        }
        {
            const std::lock_guard lock(_mutex);
            ++_id;
            _stopRequested = false;
            _status = "starting";
            _settings = settings;
            _renderer.clear();
            _token = streamToken;
            _note.clear();
            _error.clear();
            _port = 0;
        }
        _thread = std::thread([this, settings, snapshot, streamToken = std::move(streamToken),
                               editorToken = std::move(editorToken)]
        {
            Run(settings, snapshot, streamToken, editorToken);
        });
        return {};
    }

    void HostRemotePlay::Stop()
    {
        const std::lock_guard lock(_mutex);
        _stopRequested = true;
        if (_status == "starting" || _status == "running")
        {
            _status = "ended";
        }
        _port = 0;
        if (_child != nullptr)
        {
            _child->Terminate();
        }
    }

    uint16_t HostRemotePlay::StreamPort() const
    {
        const std::lock_guard lock(_mutex);
        return _port;
    }

    nlohmann::json HostRemotePlay::State() const
    {
        const std::lock_guard lock(_mutex);
        nlohmann::json state{{"status", _status}, {"id", _id}};
        if (_id == 0)
        {
            return state;
        }
        state["codec"] = _settings.codec;
        state["width"] = _settings.width;
        state["height"] = _settings.height;
        state["fps"] = _settings.fps;
        state["bitrateKbps"] = _settings.bitrateKbps;
        if (!_renderer.empty())
        {
            state["renderer"] = _renderer;
        }
        if (_status == "running")
        {
            state["port"] = _port;
            state["token"] = _token;
        }
        if (!_note.empty())
        {
            state["note"] = _note;
        }
        if (!_error.empty())
        {
            state["error"] = _error;
        }
        return state;
    }

    void HostRemotePlay::Run(const RemotePlaySettings settings, const std::filesystem::path snapshot,
                             const std::string streamToken, const std::string editorToken)
    {
        for (const char *renderer : {"vulkan", "software"})
        {
            std::vector<std::string> arguments{
                "--port", "0",
                "--project", _config.projectRoot.string(),
                "--renderer", renderer,
                "--play", snapshot.string(),
                "--token-env", EditorTokenVariable,
                "--stream-token-env", StreamTokenVariable,
                "--stream-codec", settings.codec,
                "--stream-size", std::format("{}x{}", settings.width, settings.height),
                "--stream-fps", std::to_string(settings.fps),
                "--stream-bitrate", std::to_string(settings.bitrateKbps),
                "--exit-on-disconnect",
                "--exit-on-stdin-eof"};
            if (_config.allowPlugins)
            {
                arguments.emplace_back("--allow-plugins");
            }
            ProcessTreeOptions options;
            options.environment = {{StreamTokenVariable, streamToken}, {EditorTokenVariable, editorToken}};
            options.keepInputOpen = true;

            std::string error;
            std::unique_ptr<ProcessTree> child = ProcessTree::Start(_config.program, arguments, error, options);
            {
                const std::lock_guard lock(_mutex);
                if (_stopRequested)
                {
                    return; // the child, if any, ends with `child`
                }
                if (!child)
                {
                    _status = "failed";
                    _error = "The play host could not be started: " + error;
                    return;
                }
                _child = child.get();
                _renderer = renderer;
            }

            // Its output, read to the end so it never blocks on a full pipe; the last lines say why it failed
            std::string pending;
            std::deque<std::string> last;
            bool ready = false;
            bool timedOut = false;
            const auto deadline = std::chrono::steady_clock::now() + _config.readyTimeout;
            while (child->Read(pending, std::chrono::milliseconds(200)))
            {
                std::size_t end = 0;
                while ((end = pending.find('\n')) != std::string::npos)
                {
                    std::string line = pending.substr(0, end);
                    pending.erase(0, end + 1);
                    if (const uint16_t port = ReadyStreamPort(line); port != 0 && !ready)
                    {
                        ready = true;
                        const std::lock_guard lock(_mutex);
                        if (!_stopRequested)
                        {
                            _status = "running";
                            _port = port;
                        }
                    }
                    last.push_back(line.substr(0, 400));
                    if (last.size() > 8)
                    {
                        last.pop_front();
                    }
                }
                if (pending.size() > 64u * 1024u)
                {
                    pending.clear(); // a line with no end is not one of ours
                }
                if (!ready && !timedOut && std::chrono::steady_clock::now() >= deadline)
                {
                    timedOut = true;
                    child->Terminate();
                }
            }
            const int exitCode = child->Wait();

            const std::lock_guard lock(_mutex);
            _child = nullptr;
            _port = 0;
            if (_stopRequested)
            {
                return;
            }
            std::string tail;
            for (const std::string &line : last)
            {
                tail += "\n" + line;
            }
            if (ready)
            {
                _status = "ended";
                if (exitCode != 0)
                {
                    _error = std::format("The play host ended with code {}:{}", exitCode, tail);
                }
                return;
            }
            if (std::string_view(renderer) == "vulkan")
            {
                _note = "The play did not start with the Vulkan renderer, so it draws in software: fine for 2D and "
                        "unlit scenes only";
                continue;
            }
            _status = "failed";
            _error = timedOut ? std::format("The play host was not ready in time:{}", tail)
                              : std::format("The play host ended with code {} before it was ready:{}", exitCode, tail);
        }
    }
}

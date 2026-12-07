#include "editor-server/PlayStream.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace N2Engine::Editor
{
    namespace
    {
#ifdef _WIN32
        using NativeSocket = SOCKET;
        constexpr std::intptr_t NoSocket = static_cast<std::intptr_t>(INVALID_SOCKET);
        constexpr int SendFlags = 0;

        bool WouldBlock()
        {
            return WSAGetLastError() == WSAEWOULDBLOCK;
        }

        bool SetNonBlocking(const NativeSocket socket)
        {
            u_long enable = 1;
            return ioctlsocket(socket, FIONBIO, &enable) == 0;
        }

        void CloseSocket(const std::intptr_t socket)
        {
            if (socket != NoSocket)
            {
                closesocket(static_cast<NativeSocket>(socket));
            }
        }
#else
        using NativeSocket = int;
        constexpr std::intptr_t NoSocket = -1;
#ifdef MSG_NOSIGNAL
        // A write to a viewer that has gone is an error return, never a SIGPIPE
        constexpr int SendFlags = MSG_NOSIGNAL;
#else
        constexpr int SendFlags = 0;
#endif

        bool WouldBlock()
        {
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        }

        bool SetNonBlocking(const NativeSocket socket)
        {
            const int flags = fcntl(socket, F_GETFL, 0);
            return flags >= 0 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0;
        }

        void CloseSocket(const std::intptr_t socket)
        {
            if (socket != NoSocket)
            {
                close(static_cast<NativeSocket>(socket));
            }
        }
#endif

        NativeSocket Native(const std::intptr_t socket)
        {
            return static_cast<NativeSocket>(socket);
        }

        void AppendLittleEndian(std::vector<uint8_t> &out, const uint64_t value, const int bytes)
        {
            for (int i = 0; i < bytes; ++i)
            {
                out.push_back(static_cast<uint8_t>(value >> (8 * i)));
            }
        }

        /// Reads what is there into `in` (no further than `limit` bytes held). False when the peer is gone
        bool ReadAvailable(const std::intptr_t socket, std::vector<uint8_t> &in, const std::size_t limit)
        {
            char buffer[4096];
            while (in.size() < limit)
            {
                const auto received = recv(Native(socket), buffer, static_cast<int>(sizeof(buffer)), 0);
                if (received > 0)
                {
                    in.insert(in.end(), buffer, buffer + received);
                    continue;
                }
                return received < 0 && WouldBlock();
            }
            return true;
        }

        enum class Parsed
        {
            Incomplete,
            Packet,
            Invalid,
        };

        /// Takes the first whole packet of `in`; one of more than `maxBytes` (type and body), or of none, is Invalid
        Parsed TakePacket(std::vector<uint8_t> &in, const std::size_t maxBytes, uint8_t &type, std::string &body)
        {
            if (in.size() < 4)
            {
                return Parsed::Incomplete;
            }
            const uint32_t length = static_cast<uint32_t>(in[0]) | static_cast<uint32_t>(in[1]) << 8 |
                                    static_cast<uint32_t>(in[2]) << 16 | static_cast<uint32_t>(in[3]) << 24;
            if (length == 0 || length > maxBytes)
            {
                return Parsed::Invalid;
            }
            if (in.size() < 4u + length)
            {
                return Parsed::Incomplete;
            }
            type = in[4];
            body.assign(in.begin() + 5, in.begin() + 4 + length);
            in.erase(in.begin(), in.begin() + 4 + length);
            return Parsed::Packet;
        }

        /// The same time whatever the guess, so a wrong token says nothing about the right one
        bool TokenMatches(const std::string &expected, const std::string &given)
        {
            unsigned difference = expected.size() == given.size() ? 0u : 1u;
            for (std::size_t i = 0; i < expected.size(); ++i)
            {
                const char other = i < given.size() ? given[i] : '\0';
                difference |= static_cast<unsigned char>(expected[i] ^ other);
            }
            return difference == 0;
        }
    }

    std::string PlayStreamConfigJson(const PlayStreamConfig &config)
    {
        nlohmann::json json{
            {"version", 1},
            {"codec", config.codec},
            {"width", config.width},
            {"height", config.height},
            {"fps", config.fps},
            {"bitrateKbps", config.bitrateKbps},
            {"renderer", config.renderer},
            {"audio", nullptr},
        };
        if (config.audioChannels > 0)
        {
            json["audio"] = {{"codec", "opus"}, {"sampleRate", 48000}, {"channels", config.audioChannels}};
        }
        return json.dump();
    }

    std::vector<uint8_t> EncodePlayStreamPacket(const PlayStreamPacket type, const std::span<const uint8_t> body)
    {
        std::vector<uint8_t> packet;
        packet.reserve(5 + body.size());
        AppendLittleEndian(packet, body.size() + 1, 4);
        packet.push_back(static_cast<uint8_t>(type));
        packet.insert(packet.end(), body.begin(), body.end());
        return packet;
    }

    std::vector<uint8_t> PlayStreamVideoBody(const bool keyframe, const uint64_t timestampUs,
                                             const std::span<const uint8_t> data)
    {
        std::vector<uint8_t> body;
        body.reserve(9 + data.size());
        body.push_back(keyframe ? 1 : 0);
        AppendLittleEndian(body, timestampUs, 8);
        body.insert(body.end(), data.begin(), data.end());
        return body;
    }

    std::vector<uint8_t> PlayStreamAudioBody(const uint64_t timestampUs, const std::span<const uint8_t> data)
    {
        std::vector<uint8_t> body;
        body.reserve(8 + data.size());
        AppendLittleEndian(body, timestampUs, 8);
        body.insert(body.end(), data.begin(), data.end());
        return body;
    }

    PlayStreamServer::PlayStreamServer(std::string token, Clock clock)
        : _token(std::move(token)), _clock(std::move(clock)), _listener(NoSocket)
    {
        if (!_clock)
        {
            _clock = [] { return std::chrono::steady_clock::now(); };
        }
        _viewer.socket = NoSocket;
    }

    PlayStreamServer::~PlayStreamServer()
    {
        Close();
#ifdef _WIN32
        if (_sockets)
        {
            WSACleanup();
        }
#endif
    }

    std::string PlayStreamServer::Listen(const uint16_t port)
    {
        if (_token.empty() || _token.size() > PlayStreamMaxTokenBytes)
        {
            return std::format("The stream's token must be 1 to {} bytes", PlayStreamMaxTokenBytes);
        }
#ifdef _WIN32
        if (!_sockets)
        {
            WSADATA data{};
            if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            {
                return "Couldn't start the sockets";
            }
        }
#endif
        _sockets = true;

        const auto listener = static_cast<std::intptr_t>(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (listener == NoSocket)
        {
            return "Couldn't create the stream's socket";
        }
#ifndef _WIN32
        // On Windows SO_REUSEADDR would let another process take the port
        const int reuse = 1;
        setsockopt(Native(listener), SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
        socklen_t size = sizeof(address);
        if (bind(Native(listener), reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 ||
            listen(Native(listener), 8) != 0 ||
            getsockname(Native(listener), reinterpret_cast<sockaddr *>(&address), &size) != 0 ||
            !SetNonBlocking(Native(listener)))
        {
            CloseSocket(listener);
            return std::format("Couldn't listen for the stream on 127.0.0.1:{}", port);
        }
        _listener = listener;
        _port = ntohs(address.sin_port);
        return {};
    }

    bool PlayStreamServer::HasViewer() const
    {
        return _viewer.socket != NoSocket;
    }

    void PlayStreamServer::Send(const PlayStreamPacket type, const std::span<const uint8_t> body)
    {
        if (!HasViewer())
        {
            return;
        }
        // What was written is dropped here, not after every send, so a slow viewer doesn't cost a move per write
        if (_sent > 0 && _sent * 2 >= _out.size())
        {
            _out.erase(_out.begin(), _out.begin() + static_cast<std::ptrdiff_t>(_sent));
            _sent = 0;
        }
        const std::vector<uint8_t> packet = EncodePlayStreamPacket(type, body);
        _out.insert(_out.end(), packet.begin(), packet.end());
    }

    PlayStreamServer::Events PlayStreamServer::Pump()
    {
        Events events;
        Accept();
        PumpPending(events);
        PumpViewer(events);
        return events;
    }

    void PlayStreamServer::Accept()
    {
        while (_listener != NoSocket)
        {
            const auto accepted = static_cast<std::intptr_t>(accept(Native(_listener), nullptr, nullptr));
            if (accepted == NoSocket)
            {
                return;
            }
            if (_pending.size() >= PlayStreamMaxPending || !SetNonBlocking(Native(accepted)))
            {
                CloseSocket(accepted);
                continue;
            }
            const int noDelay = 1;
            setsockopt(Native(accepted), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&noDelay),
                       sizeof(noDelay));
#ifdef SO_NOSIGPIPE
            const int noSignal = 1;
            setsockopt(Native(accepted), SOL_SOCKET, SO_NOSIGPIPE, &noSignal, sizeof(noSignal));
#endif
            _pending.push_back({accepted, {}, _clock() + PlayStreamHelloTimeout});
        }
    }

    void PlayStreamServer::PumpPending(Events &events)
    {
        for (std::size_t i = 0; i < _pending.size();)
        {
            Peer &peer = _pending[i];
            constexpr std::size_t maxHello = PlayStreamMaxTokenBytes + 1;
            const bool alive = ReadAvailable(peer.socket, peer.in, maxHello + 4);
            uint8_t type = 0;
            std::string body;
            const Parsed parsed = TakePacket(peer.in, maxHello, type, body);
            if (parsed == Parsed::Packet && type == static_cast<uint8_t>(PlayStreamPacket::Hello) &&
                TokenMatches(_token, body))
            {
                _viewer = std::move(peer);
                _pending.erase(_pending.begin() + static_cast<std::ptrdiff_t>(i));
                // One viewer a token: nothing else is listened to from here
                CloseSocket(_listener);
                _listener = NoSocket;
                for (const Peer &other : _pending)
                {
                    CloseSocket(other.socket);
                }
                _pending.clear();
                events.joined = true;
                return;
            }
            if (parsed != Parsed::Incomplete || !alive || _clock() >= peer.deadline)
            {
                CloseSocket(peer.socket);
                _pending.erase(_pending.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }
    }

    void PlayStreamServer::DropViewer(Events &events)
    {
        CloseSocket(_viewer.socket);
        _viewer = Peer{};
        _viewer.socket = NoSocket;
        _out.clear();
        _sent = 0;
        events.left = true;
    }

    void PlayStreamServer::PumpViewer(Events &events)
    {
        if (!HasViewer())
        {
            return;
        }
        // Room for one whole packet; the rest waits in the socket for the next Pump
        const bool alive = ReadAvailable(_viewer.socket, _viewer.in, PlayStreamMaxInboundBytes + 4);
        while (true)
        {
            uint8_t type = 0;
            std::string body;
            const Parsed parsed = TakePacket(_viewer.in, PlayStreamMaxInboundBytes, type, body);
            if (parsed == Parsed::Incomplete)
            {
                break;
            }
            if (parsed == Parsed::Packet && type == static_cast<uint8_t>(PlayStreamPacket::Input))
            {
                events.inputs.push_back(std::move(body));
            }
            else if (parsed == Parsed::Packet && type == static_cast<uint8_t>(PlayStreamPacket::KeyframeRequest))
            {
                events.keyframeRequested = true;
            }
            else
            {
                DropViewer(events);
                return;
            }
        }
        if (!alive)
        {
            DropViewer(events);
            return;
        }
        while (_sent < _out.size())
        {
            const std::size_t left = std::min<std::size_t>(_out.size() - _sent, 256u * 1024u);
            const auto written = send(Native(_viewer.socket), reinterpret_cast<const char *>(_out.data() + _sent),
                                      static_cast<int>(left), SendFlags);
            if (written > 0)
            {
                _sent += static_cast<std::size_t>(written);
                continue;
            }
            if (written < 0 && WouldBlock())
            {
                return;
            }
            DropViewer(events);
            return;
        }
        _out.clear();
        _sent = 0;
    }

    void PlayStreamServer::Close()
    {
        CloseSocket(_listener);
        _listener = NoSocket;
        for (const Peer &peer : _pending)
        {
            CloseSocket(peer.socket);
        }
        _pending.clear();
        CloseSocket(_viewer.socket);
        _viewer.socket = NoSocket;
        _viewer.in.clear();
        _out.clear();
        _sent = 0;
    }

    PlayStreamer::PlayStreamer(PlayStreamConfig config, std::string token, std::unique_ptr<PlayStreamEncoder> encoder)
        : _config(std::move(config)), _server(std::make_unique<PlayStreamServer>(std::move(token))),
          _encoder(std::move(encoder))
    {
    }

    PlayStreamer::~PlayStreamer()
    {
        Stop();
    }

    std::string PlayStreamer::Start(const uint16_t port)
    {
        if (_running.load() || _thread.joinable())
        {
            return "The stream has started already";
        }
        if (std::string error = _server->Listen(port); !error.empty())
        {
            return error;
        }
        _port = _server->Port();
        _running = true;
        _thread = std::thread([this] { Run(); });
        return {};
    }

    void PlayStreamer::Stop()
    {
        _running = false;
        _wake.notify_all();
        if (_thread.joinable())
        {
            _thread.join();
        }
        _server->Close();
        _hasViewer = false;
    }

    bool PlayStreamer::FrameDue(const std::chrono::steady_clock::time_point now)
    {
        // A little early is on time: the game's own frames, which this is asked between, don't land exactly
        if (now + std::chrono::milliseconds(4) < _nextFrame)
        {
            return false;
        }
        const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(1.0 / std::max<uint32_t>(_config.fps, 1)));
        _nextFrame += interval;
        if (_nextFrame <= now)
        {
            _nextFrame = now + interval; // fell behind (or the first frame): no burst to catch up
        }
        return true;
    }

    void PlayStreamer::SubmitFrame(std::vector<uint8_t> rgba)
    {
        {
            const std::lock_guard lock(_mutex);
            _frame = std::move(rgba);
            _frameTime = std::chrono::steady_clock::now();
        }
        _wake.notify_one();
    }

    void PlayStreamer::SubmitAudio(const std::span<const float> interleaved)
    {
        if (_config.audioChannels == 0 || interleaved.empty())
        {
            return;
        }
        {
            const std::lock_guard lock(_mutex);
            _audio.insert(_audio.end(), interleaved.begin(), interleaved.end());
            const std::size_t most = static_cast<std::size_t>(48000) * _config.audioChannels;
            if (_audio.size() > most)
            {
                _audio.erase(_audio.begin(), _audio.end() - static_cast<std::ptrdiff_t>(most));
            }
        }
        _wake.notify_one();
    }

    std::vector<std::string> PlayStreamer::TakeInputs()
    {
        const std::lock_guard lock(_mutex);
        return std::exchange(_inputs, {});
    }

    std::optional<std::string> PlayStreamer::TakeError()
    {
        const std::lock_guard lock(_mutex);
        return std::exchange(_error, std::nullopt);
    }

    void PlayStreamer::Run()
    {
        using std::chrono::microseconds;
        // Inputs waiting for the game's thread: more than this and the newest are dropped
        constexpr std::size_t MaxWaitingInputs = 256;

        bool forceKeyframe = true;
        std::chrono::steady_clock::time_point joinedAt{};
        uint64_t audioPackets = 0;
        std::optional<uint64_t> audioStartUs;

        const auto sinceJoin = [&joinedAt](const std::chrono::steady_clock::time_point time)
        {
            return time > joinedAt
                       ? static_cast<uint64_t>(std::chrono::duration_cast<microseconds>(time - joinedAt).count())
                       : uint64_t{0};
        };
        const auto fail = [this](std::string why)
        {
            {
                const std::lock_guard lock(_mutex);
                _error = std::move(why);
            }
            _server->Close();
            _hasViewer = false;
            _left = true;
        };

        // Both of a turn's pumps can see any of these: a viewer can join, type or leave during either
        const auto handle = [&](PlayStreamServer::Events events)
        {
            if (events.joined)
            {
                joinedAt = std::chrono::steady_clock::now();
                forceKeyframe = true;
                audioPackets = 0;
                audioStartUs.reset();
                const std::string json = PlayStreamConfigJson(_config);
                _server->Send(PlayStreamPacket::Config,
                              {reinterpret_cast<const uint8_t *>(json.data()), json.size()});
                {
                    const std::lock_guard lock(_mutex);
                    _frame.clear();
                    _audio.clear();
                }
                _hasViewer = true;
                _joined = true;
            }
            forceKeyframe = forceKeyframe || events.keyframeRequested;
            if (!events.inputs.empty())
            {
                const std::lock_guard lock(_mutex);
                for (std::string &input : events.inputs)
                {
                    if (_inputs.size() < MaxWaitingInputs)
                    {
                        _inputs.push_back(std::move(input));
                    }
                }
            }
            if (events.left)
            {
                _hasViewer = false;
                _left = true;
            }
        };

        while (_running.load())
        {
            handle(_server->Pump());

            std::vector<uint8_t> frame;
            std::chrono::steady_clock::time_point frameTime;
            std::vector<float> audio;
            {
                const std::lock_guard lock(_mutex);
                frame = std::exchange(_frame, {});
                frameTime = _frameTime;
                audio = std::exchange(_audio, {});
            }

            if (_server->HasViewer() && !frame.empty() && _server->Backlog() <= PlayStreamVideoBacklogBytes)
            {
                auto encoded = _encoder->EncodeVideo(frame, forceKeyframe);
                if (!encoded)
                {
                    fail("The video encoder failed: " + encoded.error());
                    continue;
                }
                if (!encoded->data.empty())
                {
                    forceKeyframe = forceKeyframe && !encoded->keyframe;
                    _server->Send(PlayStreamPacket::Video,
                                  PlayStreamVideoBody(encoded->keyframe, sinceJoin(frameTime), encoded->data));
                }
            }
            if (_server->HasViewer() && !audio.empty())
            {
                auto packets = _encoder->EncodeAudio(audio);
                if (!packets)
                {
                    fail("The audio encoder failed: " + packets.error());
                    continue;
                }
                for (const std::vector<uint8_t> &packet : *packets)
                {
                    if (!audioStartUs)
                    {
                        audioStartUs = sinceJoin(std::chrono::steady_clock::now());
                    }
                    const uint64_t timestamp = *audioStartUs + audioPackets++ * 20000u;
                    if (_server->Backlog() <= PlayStreamAudioBacklogBytes)
                    {
                        _server->Send(PlayStreamPacket::Audio, PlayStreamAudioBody(timestamp, packet));
                    }
                }
            }

            // What was just queued goes out now
            handle(_server->Pump());

            std::unique_lock lock(_mutex);
            _wake.wait_for(lock, std::chrono::milliseconds(_hasViewer.load() ? 2 : 20),
                           [this] { return !_running.load() || !_frame.empty() || !_audio.empty(); });
        }
    }
}

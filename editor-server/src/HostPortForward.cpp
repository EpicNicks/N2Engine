#include "editor-server/HostPortForward.hpp"

#include <algorithm>
#include <cstring>
#include <format>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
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

        int LastError()
        {
            return WSAGetLastError();
        }

        bool WouldBlock(const int error)
        {
            return error == WSAEWOULDBLOCK;
        }

        bool SetNonBlocking(const NativeSocket socket)
        {
            u_long enable = 1;
            return ioctlsocket(socket, FIONBIO, &enable) == 0;
        }

        std::string Describe(const int error)
        {
            return std::format("socket error {}", error);
        }

        constexpr int SendFlags = 0;
#else
        using NativeSocket = int;
        constexpr std::intptr_t NoSocket = -1;

        int LastError()
        {
            return errno;
        }

        bool WouldBlock(const int error)
        {
            return error == EAGAIN || error == EWOULDBLOCK;
        }

        bool SetNonBlocking(const NativeSocket socket)
        {
            const int flags = fcntl(socket, F_GETFL, 0);
            return flags >= 0 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0;
        }

        std::string Describe(const int error)
        {
            return std::strerror(error);
        }

#ifdef MSG_NOSIGNAL
        // A write to a game that already closed is an error return, never a SIGPIPE
        constexpr int SendFlags = MSG_NOSIGNAL;
#else
        constexpr int SendFlags = 0;
#endif
#endif

        NativeSocket Native(const std::intptr_t socket)
        {
            return static_cast<NativeSocket>(socket);
        }

        /// How much is read from a game socket at a time
        constexpr std::size_t ReadSlice = 64u * 1024u;
    }

    HostPortForwarder::HostPortForwarder(Limits limits, Clock clock) : _limits(limits), _clock(std::move(clock))
    {
        if (!_clock)
        {
            _clock = [] { return std::chrono::steady_clock::now(); };
        }
        _limits.maxStreams = std::max<std::size_t>(_limits.maxStreams, 1);
        _limits.bufferBytes = std::max<std::size_t>(_limits.bufferBytes, 1);
        _limits.maxChunk = std::max<uint32_t>(_limits.maxChunk, 1);
        _limits.bytesPerSecond = std::max<uint64_t>(_limits.bytesPerSecond, 1);
        _budget = _limits.bytesPerSecond;
        _refilled = _clock();
    }

    HostPortForwarder::~HostPortForwarder()
    {
        CloseAll();
    }

    void HostPortForwarder::CloseSocket(const std::intptr_t socket)
    {
        if (socket == NoSocket)
        {
            return;
        }
#ifdef _WIN32
        closesocket(Native(socket));
#else
        close(Native(socket));
#endif
    }

    std::string HostPortForwarder::Open(const uint16_t port, uint32_t &stream)
    {
        stream = 0;
        if (port == 0)
        {
            return "No game is being served";
        }
        {
            const std::lock_guard lock(_mutex);
            if (_streams.size() >= _limits.maxStreams)
            {
                return std::format("Too many streams to the game (at most {}): close one first", _limits.maxStreams);
            }
        }

        // Connected outside the lock: a connect to the loopback answers at once, but nothing else waits on it either way
        const NativeSocket socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (static_cast<std::intptr_t>(socket) == NoSocket)
        {
            return std::format("Couldn't make a socket for the game: {}", Describe(LastError()));
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(socket, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0)
        {
            const int error = LastError();
            CloseSocket(static_cast<std::intptr_t>(socket));
            return std::format("Couldn't reach the game on the host's port {}: {}", port, Describe(error));
        }
        if (!SetNonBlocking(socket))
        {
            const int error = LastError();
            CloseSocket(static_cast<std::intptr_t>(socket));
            return std::format("Couldn't set up the game's socket: {}", Describe(error));
        }
        const int noDelay = 1;
        (void)::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&noDelay), sizeof(noDelay));
#if defined(SO_NOSIGPIPE)
        const int noSigPipe = 1;
        (void)::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
#endif

        const std::lock_guard lock(_mutex);
        if (_streams.size() >= _limits.maxStreams)
        {
            CloseSocket(static_cast<std::intptr_t>(socket));
            return std::format("Too many streams to the game (at most {}): close one first", _limits.maxStreams);
        }
        stream = _nextId++;
        if (_nextId == 0)
        {
            _nextId = 1;
        }
        Stream &added = _streams[stream];
        added.socket = static_cast<std::intptr_t>(socket);
        added.port = port;
        return {};
    }

    void HostPortForwarder::PumpLocked(Stream &stream)
    {
        if (stream.failed)
        {
            return;
        }
        const NativeSocket socket = Native(stream.socket);
        // Towards the game: as much as it takes now
        while (!stream.out.empty() && !stream.eof)
        {
            const int chunk = static_cast<int>(std::min<std::size_t>(stream.out.size(), ReadSlice));
            const auto sent = ::send(socket, reinterpret_cast<const char *>(stream.out.data()), chunk, SendFlags);
            if (sent > 0)
            {
                stream.out.erase(stream.out.begin(), stream.out.begin() + sent);
                continue;
            }
            const int error = LastError();
            if (sent < 0 && WouldBlock(error))
            {
                break;
            }
            stream.failed = true;
            stream.error = std::format("The game's connection failed: {}", Describe(error));
            return;
        }
        // From the game: up to the buffer's room, then TCP holds the rest back
        while (!stream.eof && stream.in.size() < _limits.bufferBytes)
        {
            const std::size_t room = std::min(_limits.bufferBytes - stream.in.size(), ReadSlice);
            const std::size_t before = stream.in.size();
            stream.in.resize(before + room);
            const auto received = ::recv(socket, reinterpret_cast<char *>(stream.in.data() + before), static_cast<int>(room), 0);
            if (received > 0)
            {
                stream.in.resize(before + static_cast<std::size_t>(received));
                continue;
            }
            stream.in.resize(before);
            if (received == 0)
            {
                // The game closed its side: what it still wanted to read can never be sent
                stream.eof = true;
                stream.out.clear();
                break;
            }
            const int error = LastError();
            if (WouldBlock(error))
            {
                break;
            }
            stream.failed = true;
            stream.error = std::format("The game's connection failed: {}", Describe(error));
            return;
        }
    }

    void HostPortForwarder::PumpLocked()
    {
        for (auto &[id, stream] : _streams)
        {
            PumpLocked(stream);
        }
    }

    bool HostPortForwarder::OverLocked(const Stream &stream)
    {
        return stream.failed || (stream.eof && stream.in.empty());
    }

    void HostPortForwarder::RefillLocked()
    {
        const auto now = _clock();
        if (now <= _refilled)
        {
            // A clock that went backwards refills nothing and starts again from now
            _refilled = now;
            return;
        }
        const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(now - _refilled).count();
        const uint64_t earned = static_cast<uint64_t>(elapsedUs) * _limits.bytesPerSecond / 1'000'000u;
        if (earned == 0)
        {
            return;
        }
        _budget = std::min(_limits.bytesPerSecond, _budget + earned);
        _refilled = now;
    }

    std::string HostPortForwarder::Exchange(const uint32_t id, std::span<const uint8_t> outgoing, const uint32_t maxBytes,
                                            PortExchange &result)
    {
        result = PortExchange{};
        const std::lock_guard lock(_mutex);
        const auto found = _streams.find(id);
        if (found == _streams.end())
        {
            return std::format("There is no stream {} (it was closed)", id);
        }
        Stream &stream = found->second;
        PumpLocked(stream);

        if (!stream.eof && !stream.failed && !outgoing.empty())
        {
            const std::size_t room = _limits.bufferBytes - std::min(_limits.bufferBytes, stream.out.size());
            const std::size_t taken = std::min(room, outgoing.size());
            stream.out.insert(stream.out.end(), outgoing.begin(), outgoing.begin() + static_cast<std::ptrdiff_t>(taken));
            result.accepted = static_cast<uint32_t>(taken);
            PumpLocked(stream);
        }

        RefillLocked();
        const uint64_t wanted = std::min<uint64_t>({maxBytes, _limits.maxChunk, stream.in.size(), _budget});
        if (wanted > 0)
        {
            result.data.assign(stream.in.begin(), stream.in.begin() + static_cast<std::ptrdiff_t>(wanted));
            stream.in.erase(stream.in.begin(), stream.in.begin() + static_cast<std::ptrdiff_t>(wanted));
            _budget -= wanted;
            // Room again: read on, so the next call has something
            PumpLocked(stream);
        }

        result.window = static_cast<uint32_t>(_limits.bufferBytes - std::min(_limits.bufferBytes, stream.out.size()));
        if (OverLocked(stream))
        {
            result.closed = true;
            result.error = stream.error;
            result.window = 0;
            CloseSocket(stream.socket);
            _streams.erase(found);
        }
        return {};
    }

    void HostPortForwarder::Close(const uint32_t id)
    {
        const std::lock_guard lock(_mutex);
        const auto found = _streams.find(id);
        if (found == _streams.end())
        {
            return;
        }
        CloseSocket(found->second.socket);
        _streams.erase(found);
    }

    void HostPortForwarder::CloseAll()
    {
        const std::lock_guard lock(_mutex);
        for (auto &[id, stream] : _streams)
        {
            CloseSocket(stream.socket);
        }
        _streams.clear();
    }

    void HostPortForwarder::Follow(const uint16_t port, const uint16_t other)
    {
        const std::lock_guard lock(_mutex);
        for (auto it = _streams.begin(); it != _streams.end();)
        {
            // A stream's port is never 0
            if (it->second.port != port && it->second.port != other)
            {
                CloseSocket(it->second.socket);
                it = _streams.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    std::vector<uint32_t> HostPortForwarder::Ready()
    {
        const std::lock_guard lock(_mutex);
        PumpLocked();
        std::vector<uint32_t> ready;
        for (const auto &[id, stream] : _streams)
        {
            if (!stream.in.empty() || OverLocked(stream))
            {
                ready.push_back(id);
            }
        }
        return ready;
    }

    std::size_t HostPortForwarder::Count() const
    {
        const std::lock_guard lock(_mutex);
        return _streams.size();
    }
}

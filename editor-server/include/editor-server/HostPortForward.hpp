#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace N2Engine::Editor
{
    /// What one PortData did for one stream
    struct PortExchange
    {
        /// How many of the client's bytes the host took for the game (the rest did not fit: the client sends them again)
        uint32_t accepted = 0;
        /// How many more bytes the stream's buffer towards the game holds now
        uint32_t window = 0;
        /// The stream is over (the game closed it and everything it sent was read, or it failed): its id is gone
        bool closed = false;
        /// Why it failed, when it did (empty for a plain close)
        std::string error;
        /// The game's bytes for the client
        std::vector<uint8_t> data;
    };

    /// HostPortForwarder's bounds (protocol.json's PortData documents the defaults)
    struct PortForwardLimits
    {
        /// Streams open at once (a browser opens a few to one server)
        std::size_t maxStreams = 32;
        /// Bytes buffered per stream and direction
        std::size_t bufferBytes = 256u * 1024u;
        /// The most one answer carries
        uint32_t maxChunk = 256u * 1024u;
        /// The bandwidth cap: bytes per second towards the client, all streams together
        uint64_t bytesPerSecond = 16ull * 1024ull * 1024ull;
    };

    /**
     * "Through the editor" (protocol 1.43.0, frontend #106): the game a served build listens to on the host's loopback
     * (BuildState.servePort, 1.42.0) is reached over the editor's own connection instead of a second ssh forward. The
     * client opens a stream (PortOpen), the host connects to 127.0.0.1:<the served port> and nothing else, and the bytes go
     * both ways in PortData requests and answers; PortClose ends a stream.
     *
     * The editor protocol is one request and one answer, in order, so the host never pushes: the client polls, and each
     * call moves what it can without waiting. Flow control is bounded buffers: towards the game, a stream takes at most
     * `bufferBytes` (the answer says how many it took and how much room is left); from the game, the host reads at most
     * `bufferBytes` ahead of the client and then stops reading, so TCP itself slows the game's sending down. Every answer
     * carries at most `maxChunk` bytes, and all streams together send the client at most `bytesPerSecond` (a byte budget
     * that refills over time, a second's worth at most), so a game cannot crowd the editor's own commands out of the
     * connection.
     *
     * Thread-safe (one mutex); the sockets are non-blocking once connected.
     */
    class HostPortForwarder
    {
    public:
        using Clock = std::function<std::chrono::steady_clock::time_point()>;

        using Limits = PortForwardLimits;

        /// An empty clock is std::chrono::steady_clock
        explicit HostPortForwarder(Limits limits = {}, Clock clock = {});
        ~HostPortForwarder();
        HostPortForwarder(const HostPortForwarder &) = delete;
        HostPortForwarder &operator=(const HostPortForwarder &) = delete;

        [[nodiscard]] const Limits &GetLimits() const { return _limits; }

        /// Connects a new stream to 127.0.0.1:port. Empty when it did (stream is its id, never 0 and never reused), else why
        /// not (too many streams, nothing listens there).
        [[nodiscard]] std::string Open(uint16_t port, uint32_t &stream);
        /**
         * Gives the game `outgoing` (as much as fits) and takes up to maxBytes (cut to maxChunk and the bandwidth budget) of
         * what it sent. Empty when the stream exists, else why not. A stream reported closed here is forgotten.
         */
        [[nodiscard]] std::string Exchange(uint32_t stream, std::span<const uint8_t> outgoing, uint32_t maxBytes,
                                           PortExchange &result);
        /// Ends a stream (nothing when there is none)
        void Close(uint32_t stream);
        /// Ends every stream (the session ended)
        void CloseAll();
        /// Ends every stream that reaches neither `port` nor `other` (0: no such server); two zeros end them all (the game
        /// stopped being served, or moved)
        void Follow(uint16_t port, uint16_t other = 0);
        /// The streams with bytes or an end for the client, oldest first (moves what it can first)
        [[nodiscard]] std::vector<uint32_t> Ready();
        [[nodiscard]] std::size_t Count() const;

    private:
        struct Stream
        {
            /// The native socket (a SOCKET on Windows, a file descriptor elsewhere)
            std::intptr_t socket = -1;
            uint16_t port = 0;
            /// From the game, not yet taken by the client
            std::vector<uint8_t> in;
            /// From the client, not yet taken by the game
            std::vector<uint8_t> out;
            /// The game closed its side
            bool eof = false;
            /// A socket error ended it (error says which)
            bool failed = false;
            std::string error;
        };

        void PumpLocked();
        void PumpLocked(Stream &stream);
        /// The stream has nothing more for the client and never will
        [[nodiscard]] static bool OverLocked(const Stream &stream);
        void RefillLocked();
        static void CloseSocket(std::intptr_t socket);

        Limits _limits;
        Clock _clock;
        mutable std::mutex _mutex;
        std::map<uint32_t, Stream> _streams;
        uint32_t _nextId = 1;
        /// The bandwidth budget, in bytes, and when it was last refilled
        uint64_t _budget = 0;
        std::chrono::steady_clock::time_point _refilled{};
    };
}

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

// Remote Play's stream (frontend issue #105; orchestrator/proposals/remote-play-105.md): a play host started with
// --stream-token-env draws its game at a paced rate, encodes the picture and the sound and serves them to one viewer on a
// loopback port of its own, which the editor reaches through an ssh forward or through its editor connection. The viewer
// sends its input back on the same connection. Nothing here depends on a codec (PlayStreamEncoder is the seam), so the
// framing, the token check and the flow control are built and tested by every build.
//
// The wire, both ways: u32 length (little-endian; of what follows), u8 type, length - 1 bytes of body.
//
//   viewer -> host  0x10 Hello            the token's bytes. The first packet, or the connection is closed
//                   0x11 Input            a JSON array of InputEvent objects, as SendInput takes them
//                   0x12 KeyframeRequest  no body: the viewer's decoder wants to start over
//   host -> viewer  0x01 Config           JSON, once, after Hello (PlayStreamConfigJson)
//                   0x02 Video            u8 flags (1: keyframe), u64 timestamp in microseconds, one access unit
//                   0x03 Audio            u64 timestamp in microseconds, one Opus packet (20 ms)
//
// The token is good for one viewer: once one has said Hello with it the port stops listening, and when that viewer leaves
// the stream is over.

namespace N2Engine::Editor
{
    enum class PlayStreamPacket : uint8_t
    {
        Config = 0x01,
        Video = 0x02,
        Audio = 0x03,
        Hello = 0x10,
        Input = 0x11,
        KeyframeRequest = 0x12,
    };

    /// The most a packet from the viewer holds (type and body); a longer one ends the connection
    inline constexpr std::size_t PlayStreamMaxInboundBytes = 64u * 1024u;
    /// The longest token a stream accepts
    inline constexpr std::size_t PlayStreamMaxTokenBytes = 1024;
    /// A video frame isn't encoded while the viewer is this far behind: the stream stays decodable, with a lower frame rate
    inline constexpr std::size_t PlayStreamVideoBacklogBytes = 512u * 1024u;
    /// An audio packet is dropped while the viewer is this far behind
    inline constexpr std::size_t PlayStreamAudioBacklogBytes = 2u * 1024u * 1024u;
    /// How long a connection has to say Hello
    inline constexpr std::chrono::seconds PlayStreamHelloTimeout{5};
    /// Connections that haven't said Hello yet, at once; a further one is closed at once
    inline constexpr std::size_t PlayStreamMaxPending = 4;

    struct PlayStreamConfig
    {
        std::string codec = "vp9"; // "vp9", "h264" or "av1"
        uint32_t width = 960;
        uint32_t height = 540;
        uint32_t fps = 30;
        uint32_t bitrateKbps = 3000;
        uint32_t audioChannels = 2; // 0: the host has no sound to send
        std::string renderer;       // what draws the frames, as --renderer names it
    };

    /// The Config packet's body: {"version":1,"codec","width","height","fps","bitrateKbps","renderer",
    /// "audio":null or {"codec":"opus","sampleRate":48000,"channels"}}
    [[nodiscard]] std::string PlayStreamConfigJson(const PlayStreamConfig &config);

    /// A packet as it goes on the wire: length, type, body
    [[nodiscard]] std::vector<uint8_t> EncodePlayStreamPacket(PlayStreamPacket type, std::span<const uint8_t> body);
    [[nodiscard]] std::vector<uint8_t> PlayStreamVideoBody(bool keyframe, uint64_t timestampUs, std::span<const uint8_t> data);
    [[nodiscard]] std::vector<uint8_t> PlayStreamAudioBody(uint64_t timestampUs, std::span<const uint8_t> data);

    /**
     * The stream's socket: listens on 127.0.0.1, takes the one viewer that knows the token and moves packets without ever
     * blocking. Not thread-safe: one thread calls everything (PlayStreamer's).
     */
    class PlayStreamServer
    {
    public:
        using Clock = std::function<std::chrono::steady_clock::time_point()>;

        /// What one Pump saw
        struct Events
        {
            bool joined = false; // the viewer said Hello with the token
            bool left = false;   // the viewer is gone
            bool keyframeRequested = false;
            std::vector<std::string> inputs; // the bodies of its Input packets, in order
        };

        /// An empty clock is std::chrono::steady_clock
        explicit PlayStreamServer(std::string token, Clock clock = {});
        ~PlayStreamServer();
        PlayStreamServer(const PlayStreamServer &) = delete;
        PlayStreamServer &operator=(const PlayStreamServer &) = delete;

        /// Listens on 127.0.0.1:port (0: any free port). Empty when it does, else why not
        [[nodiscard]] std::string Listen(uint16_t port);
        /// The port it listens (or listened) on
        [[nodiscard]] uint16_t Port() const { return _port; }
        /// Accepts, reads and writes what it can without waiting
        [[nodiscard]] Events Pump();
        /// Queues a packet for the viewer (nothing without one); the next Pump writes it
        void Send(PlayStreamPacket type, std::span<const uint8_t> body);
        /// Bytes queued for the viewer and not yet written
        [[nodiscard]] std::size_t Backlog() const { return _out.size() - _sent; }
        [[nodiscard]] bool HasViewer() const;
        void Close();

    private:
        struct Peer
        {
            std::intptr_t socket = -1;
            std::vector<uint8_t> in;
            std::chrono::steady_clock::time_point deadline{};
        };

        void Accept();
        void PumpPending(Events &events);
        void PumpViewer(Events &events);
        void DropViewer(Events &events);

        std::string _token;
        Clock _clock;
        std::intptr_t _listener;
        uint16_t _port = 0;
        std::vector<Peer> _pending;
        Peer _viewer;
        std::vector<uint8_t> _out;
        std::size_t _sent = 0;
        bool _sockets = false;
    };

    struct PlayStreamVideoFrame
    {
        std::vector<uint8_t> data; // empty: the encoder skipped the frame
        bool keyframe = false;
    };

    /// The codecs, behind the stream (a build with N2ENGINE_REMOTE_PLAY has the real ones; tests have their own)
    class PlayStreamEncoder
    {
    public:
        virtual ~PlayStreamEncoder() = default;
        /// width x height RGBA8, top row first
        virtual std::expected<PlayStreamVideoFrame, std::string> EncodeVideo(std::span<const uint8_t> rgba,
                                                                            bool forceKeyframe) = 0;
        /// Interleaved float samples at 48 kHz; whole 20 ms packets come out
        virtual std::expected<std::vector<std::vector<uint8_t>>, std::string> EncodeAudio(
            std::span<const float> interleaved) = 0;
    };

    /// True when this build can encode a stream (N2ENGINE_REMOTE_PLAY)
    [[nodiscard]] bool IsPlayStreamAvailable();
    /// The build's encoders for `config`; an error in a build without them
    [[nodiscard]] std::expected<std::unique_ptr<PlayStreamEncoder>, std::string> CreatePlayStreamEncoder(
        const PlayStreamConfig &config);

    /**
     * The stream as the play host uses it: a thread of its own encodes and moves the packets, so a slow encoder or viewer
     * never holds the game's thread. The game's thread asks FrameDue, draws, and hands the picture over; only the newest
     * waits.
     */
    class PlayStreamer
    {
    public:
        PlayStreamer(PlayStreamConfig config, std::string token, std::unique_ptr<PlayStreamEncoder> encoder);
        ~PlayStreamer();
        PlayStreamer(const PlayStreamer &) = delete;
        PlayStreamer &operator=(const PlayStreamer &) = delete;

        /// Listens and starts the thread. Empty when it did, else why not
        [[nodiscard]] std::string Start(uint16_t port);
        void Stop();
        [[nodiscard]] uint16_t Port() const { return _port; }
        [[nodiscard]] const PlayStreamConfig &Config() const { return _config; }

        [[nodiscard]] bool HasViewer() const { return _hasViewer.load(); }
        /// True when the next frame should be drawn now (at most Config().fps a second); the caller then draws it
        [[nodiscard]] bool FrameDue(std::chrono::steady_clock::time_point now);
        void SubmitFrame(std::vector<uint8_t> rgba);
        /// Interleaved samples with Config().audioChannels channels; at most a second waits, the oldest going first
        void SubmitAudio(std::span<const float> interleaved);
        /// The Input packets since the last call
        [[nodiscard]] std::vector<std::string> TakeInputs();
        /// True once after a viewer joined, and once after it left
        [[nodiscard]] bool TakeJoined() { return _joined.exchange(false); }
        [[nodiscard]] bool TakeLeft() { return _left.exchange(false); }
        /// Why the stream ended itself (an encoder failed), once
        [[nodiscard]] std::optional<std::string> TakeError();

    private:
        void Run();

        PlayStreamConfig _config;
        std::unique_ptr<PlayStreamServer> _server;
        std::unique_ptr<PlayStreamEncoder> _encoder;
        uint16_t _port = 0;
        std::thread _thread;
        std::atomic<bool> _running{false};
        std::atomic<bool> _hasViewer{false};
        std::atomic<bool> _joined{false};
        std::atomic<bool> _left{false};
        std::chrono::steady_clock::time_point _nextFrame{}; // the caller's thread only

        std::mutex _mutex;
        std::condition_variable _wake;
        std::vector<uint8_t> _frame;
        std::chrono::steady_clock::time_point _frameTime{};
        std::vector<float> _audio;
        std::vector<std::string> _inputs;
        std::optional<std::string> _error;
    };
}

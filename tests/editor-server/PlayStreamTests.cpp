#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include <editor-server/PlayStream.hpp>

#include "TestSockets.hpp"

using namespace N2Engine::Editor;
using namespace std::chrono_literals;

// Remote Play's stream (frontend #105): the framing, the one-viewer token and the encoder thread's flow, over real
// loopback sockets with a stand-in encoder. The codecs have their own tests (tests/remote-play), and the CI smoke test
// (scripts/remote-play-stream-smoke.py) runs them together in a real host.

namespace
{
    const std::string Token = "a-stream-token";

    struct Packet
    {
        uint8_t type = 0;
        std::vector<uint8_t> body;
    };

    /// The viewer's end of a stream
    class Viewer
    {
    public:
        explicit Viewer(const uint16_t port) : _socket(N2TestSockets::OpenTcp())
        {
            connected = N2TestSockets::ConnectLoopback(_socket, port);
            N2TestSockets::SetReceiveTimeout(_socket, 5000);
        }

        ~Viewer() { Close(); }
        Viewer(const Viewer &) = delete;
        Viewer &operator=(const Viewer &) = delete;

        void Close()
        {
            if (_socket != N2TestSockets::InvalidHandle)
            {
                N2TestSockets::Close(_socket);
                _socket = N2TestSockets::InvalidHandle;
            }
        }

        void Send(const PlayStreamPacket type, const std::string &body)
        {
            const std::vector<uint8_t> packet = EncodePlayStreamPacket(
                type, {reinterpret_cast<const uint8_t *>(body.data()), body.size()});
            ASSERT_TRUE(N2TestSockets::SendAll(_socket, packet.data(), packet.size()));
        }

        /// The next packet; type 0 when the host closed the connection (or nothing came in time)
        Packet Receive()
        {
            Packet packet;
            uint8_t header[5];
            if (!Read(header, sizeof(header)))
            {
                return packet;
            }
            const uint32_t length = header[0] | header[1] << 8 | header[2] << 16 | static_cast<uint32_t>(header[3]) << 24;
            packet.body.resize(length - 1);
            if (!packet.body.empty() && !Read(packet.body.data(), packet.body.size()))
            {
                return {};
            }
            packet.type = header[4];
            return packet;
        }

        bool connected = false;

    private:
        bool Read(uint8_t *out, std::size_t size)
        {
            while (size > 0)
            {
                const long long received = N2TestSockets::Receive(_socket, out, size);
                if (received <= 0)
                {
                    return false;
                }
                out += received;
                size -= static_cast<std::size_t>(received);
            }
            return true;
        }

        N2TestSockets::Handle _socket;
    };

    /// A "frame" is the first byte of the picture, then 1 when it was made a keyframe; an audio packet per 960 samples
    class FakeEncoder final : public PlayStreamEncoder
    {
    public:
        std::expected<PlayStreamVideoFrame, std::string> EncodeVideo(const std::span<const uint8_t> rgba,
                                                                     const bool forceKeyframe) override
        {
            if (!rgba.empty() && rgba[0] == 0xEE)
            {
                return std::unexpected("broken");
            }
            return PlayStreamVideoFrame{{rgba.empty() ? uint8_t{0} : rgba[0]}, forceKeyframe};
        }

        std::expected<std::vector<std::vector<uint8_t>>, std::string> EncodeAudio(
            const std::span<const float> interleaved) override
        {
            return std::vector<std::vector<uint8_t>>(interleaved.size() / 960, std::vector<uint8_t>{0x42});
        }
    };

    template <typename Predicate>
    bool WaitFor(Predicate done)
    {
        const auto end = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < end)
        {
            if (done())
            {
                return true;
            }
            std::this_thread::sleep_for(2ms);
        }
        return false;
    }

    PlayStreamConfig SmallConfig()
    {
        PlayStreamConfig config;
        config.width = 16;
        config.height = 16;
        config.audioChannels = 1;
        config.renderer = "software";
        return config;
    }
}

TEST(PlayStreamTest, PacketsCarryTheirLengthAndType)
{
    const uint8_t body[] = {7, 8};
    EXPECT_EQ(EncodePlayStreamPacket(PlayStreamPacket::Video, body), (std::vector<uint8_t>{3, 0, 0, 0, 2, 7, 8}));
    EXPECT_EQ(PlayStreamVideoBody(true, 0x0102, body), (std::vector<uint8_t>{1, 2, 1, 0, 0, 0, 0, 0, 0, 7, 8}));
    EXPECT_EQ(PlayStreamAudioBody(5, body), (std::vector<uint8_t>{5, 0, 0, 0, 0, 0, 0, 0, 7, 8}));
}

TEST(PlayStreamTest, TheConfigSaysWhatIsSent)
{
    PlayStreamConfig config = SmallConfig();
    nlohmann::json json = nlohmann::json::parse(PlayStreamConfigJson(config));
    EXPECT_EQ(json.at("version"), 1);
    EXPECT_EQ(json.at("codec"), "vp9");
    EXPECT_EQ(json.at("renderer"), "software");
    EXPECT_EQ(json.at("audio").at("channels"), 1);
    config.audioChannels = 0;
    EXPECT_TRUE(nlohmann::json::parse(PlayStreamConfigJson(config)).at("audio").is_null());
}

TEST(PlayStreamTest, OnlyTheTokensViewerGetsInAndOnlyOnce)
{
    const N2TestSockets::Runtime sockets;
    PlayStreamer stream(SmallConfig(), Token, std::make_unique<FakeEncoder>());
    ASSERT_EQ(stream.Start(0), "");
    ASSERT_NE(stream.Port(), 0);

    Viewer wrong(stream.Port());
    ASSERT_TRUE(wrong.connected);
    wrong.Send(PlayStreamPacket::Hello, "a-stream-tokeN");
    EXPECT_EQ(wrong.Receive().type, 0);

    Viewer early(stream.Port());
    early.Send(PlayStreamPacket::Input, "[]"); // not Hello first
    EXPECT_EQ(early.Receive().type, 0);
    EXPECT_FALSE(stream.HasViewer());

    Viewer viewer(stream.Port());
    viewer.Send(PlayStreamPacket::Hello, Token);
    const Packet config = viewer.Receive();
    ASSERT_EQ(config.type, static_cast<uint8_t>(PlayStreamPacket::Config));
    EXPECT_TRUE(WaitFor([&] { return stream.TakeJoined(); }));
    EXPECT_TRUE(WaitFor([&] { return stream.HasViewer(); }));

    // The port stopped listening: the token is spent
    Viewer second(stream.Port());
    if (second.connected)
    {
        second.Send(PlayStreamPacket::Hello, Token);
        EXPECT_EQ(second.Receive().type, 0);
    }

    viewer.Close();
    EXPECT_TRUE(WaitFor([&] { return stream.TakeLeft(); }));
    EXPECT_FALSE(stream.HasViewer());
}

TEST(PlayStreamTest, FramesSoundAndInputCross)
{
    const N2TestSockets::Runtime sockets;
    PlayStreamer stream(SmallConfig(), Token, std::make_unique<FakeEncoder>());
    ASSERT_EQ(stream.Start(0), "");
    Viewer viewer(stream.Port());
    viewer.Send(PlayStreamPacket::Hello, Token);
    ASSERT_EQ(viewer.Receive().type, static_cast<uint8_t>(PlayStreamPacket::Config));

    // The first frame of a viewer is a keyframe, the next is not, and one asked for is again
    stream.SubmitFrame({11});
    Packet video = viewer.Receive();
    ASSERT_EQ(video.type, static_cast<uint8_t>(PlayStreamPacket::Video));
    ASSERT_EQ(video.body.size(), 10u);
    EXPECT_EQ(video.body[0], 1);
    EXPECT_EQ(video.body[9], 11);
    stream.SubmitFrame({12});
    video = viewer.Receive();
    ASSERT_EQ(video.body.size(), 10u);
    EXPECT_EQ(video.body[0], 0);

    viewer.Send(PlayStreamPacket::KeyframeRequest, "");
    viewer.Send(PlayStreamPacket::Input, R"([{"type":"releaseAll"}])");
    std::vector<std::string> inputs;
    ASSERT_TRUE(WaitFor([&]
    {
        inputs = stream.TakeInputs();
        return !inputs.empty();
    }));
    EXPECT_EQ(inputs.front(), R"([{"type":"releaseAll"}])");
    stream.SubmitFrame({13});
    video = viewer.Receive();
    ASSERT_EQ(video.body.size(), 10u);
    EXPECT_EQ(video.body[0], 1) << "the request came before the input, which has arrived";

    stream.SubmitAudio(std::vector<float>(1920, 0.0f));
    for (int packet = 0; packet < 2; ++packet)
    {
        const Packet audio = viewer.Receive();
        ASSERT_EQ(audio.type, static_cast<uint8_t>(PlayStreamPacket::Audio));
        ASSERT_EQ(audio.body.size(), 9u);
        EXPECT_EQ(audio.body[8], 0x42);
    }
}

TEST(PlayStreamTest, AFailingEncoderEndsTheStreamAndSaysWhy)
{
    const N2TestSockets::Runtime sockets;
    PlayStreamer stream(SmallConfig(), Token, std::make_unique<FakeEncoder>());
    ASSERT_EQ(stream.Start(0), "");
    Viewer viewer(stream.Port());
    viewer.Send(PlayStreamPacket::Hello, Token);
    ASSERT_EQ(viewer.Receive().type, static_cast<uint8_t>(PlayStreamPacket::Config));
    stream.SubmitFrame({0xEE});
    EXPECT_EQ(viewer.Receive().type, 0);
    std::optional<std::string> error;
    ASSERT_TRUE(WaitFor([&]
    {
        error = stream.TakeError();
        return error.has_value();
    }));
    EXPECT_NE(error->find("broken"), std::string::npos);
}

TEST(PlayStreamTest, FramesArePaced)
{
    PlayStreamConfig config = SmallConfig();
    config.fps = 30;
    PlayStreamer stream(config, Token, std::make_unique<FakeEncoder>());
    // A game loop at 60 Hz for a second asks for 30 frames
    auto now = std::chrono::steady_clock::time_point{} + 10s;
    int due = 0;
    for (int frame = 0; frame < 60; ++frame)
    {
        due += stream.FrameDue(now) ? 1 : 0;
        now += std::chrono::microseconds(16667);
    }
    EXPECT_EQ(due, 30);
}

TEST(PlayStreamTest, AnEmptyOrOverlongTokenIsRefused)
{
    PlayStreamServer empty("");
    EXPECT_NE(empty.Listen(0), "");
    PlayStreamServer longToken(std::string(PlayStreamMaxTokenBytes + 1, 'x'));
    EXPECT_NE(longToken.Listen(0), "");
}

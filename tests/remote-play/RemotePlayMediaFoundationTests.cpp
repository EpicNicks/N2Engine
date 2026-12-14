// The Windows play stream encoders (editor-server/remote-play; N2ENGINE_REMOTE_PLAY on Windows): H.264 through Media
// Foundation and Opus. The H.264 stream is checked by its structure (Annex B, the parameter sets in front of every
// keyframe, keyframes when asked for, far smaller than the frames that went in); the editor's WebCodecs decodes it. A
// machine with no Media Foundation H.264 encoder (an N edition of Windows, a server without the Media Foundation
// feature) skips those tests. Opus packets decode back to the sound that went in.
#include "RemotePlayCodecs.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>

#include <opus/opus.h>

using namespace N2Engine::RemotePlay;

namespace
{
    constexpr uint32_t Width = 320;
    constexpr uint32_t Height = 180;
    constexpr int Frames = 30;

    /// A gradient with a bright square moving across it, different every frame
    std::vector<uint8_t> TestPicture(const int frame)
    {
        std::vector<uint8_t> rgba(static_cast<size_t>(Width) * Height * 4);
        const int squareX = 20 + frame * 6;
        for (uint32_t y = 0; y < Height; ++y)
        {
            for (uint32_t x = 0; x < Width; ++x)
            {
                uint8_t *pixel = &rgba[(static_cast<size_t>(y) * Width + x) * 4];
                const bool square = static_cast<int>(x) >= squareX && static_cast<int>(x) < squareX + 40 && y >= 60 &&
                                    y < 100;
                pixel[0] = square ? 250 : static_cast<uint8_t>(x * 255 / Width);
                pixel[1] = square ? 240 : static_cast<uint8_t>(y * 255 / Height);
                pixel[2] = square ? 40 : static_cast<uint8_t>(128 + (frame % 8) * 4);
                pixel[3] = 255;
            }
        }
        return rgba;
    }

    VideoSettings Small(const VideoCodec codec)
    {
        VideoSettings settings;
        settings.codec = codec;
        settings.width = Width;
        settings.height = Height;
        settings.bitrateKbps = 1000;
        settings.keyframeInterval = 1000; // only the first frame and the one asked for
        return settings;
    }

    std::vector<int> NalTypes(const std::vector<uint8_t> &data)
    {
        std::vector<int> types;
        for (size_t i = 0; i + 3 < data.size(); ++i)
        {
            if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
            {
                types.push_back(data[i + 3] & 0x1F);
                i += 3;
            }
        }
        return types;
    }

    bool Has(const std::vector<int> &types, const int type)
    {
        return std::ranges::find(types, type) != types.end();
    }

    /// The encoder, or a skip when this machine has none
    std::unique_ptr<VideoEncoder> H264OrSkip(std::string &why)
    {
        auto encoder = CreateVideoEncoder(Small(VideoCodec::H264));
        if (!encoder)
        {
            why = encoder.error();
            return nullptr;
        }
        return std::move(*encoder);
    }
}

TEST(RemotePlayMediaFoundationTest, OnlyH264IsAvailable)
{
    const auto codecs = AvailableVideoCodecs();
    ASSERT_EQ(codecs.size(), 1u);
    EXPECT_EQ(codecs.front(), VideoCodec::H264);
    for (const VideoCodec codec : {VideoCodec::Vp9, VideoCodec::Av1})
    {
        const auto encoder = CreateVideoEncoder(Small(codec));
        ASSERT_FALSE(encoder.has_value()) << VideoCodecName(codec);
        EXPECT_NE(encoder.error().find("h264"), std::string::npos) << encoder.error();
    }
}

TEST(RemotePlayMediaFoundationTest, SettingsAreCheckedFirst)
{
    VideoSettings settings = Small(VideoCodec::H264);
    settings.height = 181;
    const auto encoder = CreateVideoEncoder(settings);
    ASSERT_FALSE(encoder.has_value());
    EXPECT_NE(encoder.error().find("even"), std::string::npos) << encoder.error();
}

TEST(RemotePlayMediaFoundationTest, H264StreamIsAnnexBWithKeyframesWhenAsked)
{
    std::string why;
    auto encoder = H264OrSkip(why);
    if (!encoder)
    {
        GTEST_SKIP() << "No Media Foundation H.264 encoder here: " << why;
    }
    std::cout << "Encoder: " << encoder->Implementation() << "\n";

    std::vector<EncodedFrame> frames;
    size_t total = 0;
    int forcedAt = -1;
    for (int i = 0; i < Frames; ++i)
    {
        auto frame = encoder->Encode(TestPicture(i), i == 15);
        ASSERT_TRUE(frame.has_value()) << "frame " << i << ": " << frame.error();
        if (i == 15)
        {
            forcedAt = static_cast<int>(frames.size());
        }
        if (!frame->data.empty())
        {
            total += frame->data.size();
            frames.push_back(std::move(*frame));
        }
    }
    // A hardware encoder may keep a frame or two back; the rest come out
    ASSERT_GE(frames.size(), static_cast<size_t>(Frames - 2)) << "frames came out";

    const auto first = NalTypes(frames.front().data);
    EXPECT_TRUE(frames.front().keyframe) << "the first frame is a keyframe";
    EXPECT_TRUE(Has(first, 7) && Has(first, 8) && Has(first, 5)) << "SPS, PPS and an IDR slice";
    EXPECT_EQ(frames.front().data[0], 0);
    EXPECT_EQ(frames.front().data[1], 0) << "Annex B start code";

    int keyframes = 0;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        const auto types = NalTypes(frames[i].data);
        EXPECT_FALSE(types.empty()) << "frame " << i << " has NAL units";
        if (frames[i].keyframe)
        {
            ++keyframes;
            EXPECT_TRUE(Has(types, 7)) << "keyframe " << i << " carries its SPS, so a decoder can start there";
        }
    }
    EXPECT_GE(keyframes, 2) << "the first frame and the one asked for at frame 15";
    bool forcedSeen = false;
    for (int i = std::max(forcedAt - 1, 1); i <= std::min(forcedAt + 2, static_cast<int>(frames.size()) - 1); ++i)
    {
        forcedSeen = forcedSeen || frames[static_cast<size_t>(i)].keyframe;
    }
    EXPECT_TRUE(forcedSeen) << "a keyframe near frame 15, where one was asked for";
    EXPECT_FALSE(frames[5].keyframe) << "frame 5 should be predicted, not a keyframe";

    const size_t raw = static_cast<size_t>(Width) * Height * 4 * Frames;
    EXPECT_LT(total, raw / 20) << "the stream (" << total << " bytes) should be far smaller than the raw frames";
}

TEST(RemotePlayMediaFoundationTest, SoftwareEncoderCanBeChosen)
{
    _putenv_s("N2_PLAY_STREAM_ENCODER", "software");
    std::string why;
    auto encoder = H264OrSkip(why);
    _putenv_s("N2_PLAY_STREAM_ENCODER", "");
    if (!encoder)
    {
        GTEST_SKIP() << "No Media Foundation H.264 software encoder here: " << why;
    }
    EXPECT_NE(encoder->Implementation().find("(software)"), std::string::npos) << encoder->Implementation();
    for (int i = 0; i < 3; ++i)
    {
        auto frame = encoder->Encode(TestPicture(i), false);
        ASSERT_TRUE(frame.has_value()) << frame.error();
        EXPECT_FALSE(frame->data.empty()) << "the software encoder gives each frame back at once";
    }
}

TEST(RemotePlayMediaFoundationTest, AFrameOfTheWrongSizeIsRefused)
{
    std::string why;
    auto encoder = H264OrSkip(why);
    if (!encoder)
    {
        GTEST_SKIP() << "No Media Foundation H.264 encoder here: " << why;
    }
    const std::vector<uint8_t> tooSmall(100);
    const auto frame = encoder->Encode(tooSmall, false);
    ASSERT_FALSE(frame.has_value());
    EXPECT_NE(frame.error().find("320x180"), std::string::npos) << frame.error();
}

TEST(RemotePlayMediaFoundationTest, OpusPacketsDecodeBackToTheSound)
{
    auto encoder = AudioEncoder::Create(2, 96);
    ASSERT_TRUE(encoder.has_value()) << encoder.error();
    std::vector<float> tone(AudioEncoder::SampleRate * 2);
    for (size_t i = 0; i < tone.size() / 2; ++i)
    {
        const float value =
            0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 440.0 * i / AudioEncoder::SampleRate));
        tone[i * 2] = value;
        tone[i * 2 + 1] = value;
    }
    auto packets = (*encoder)->Encode(tone);
    ASSERT_TRUE(packets.has_value()) << packets.error();
    ASSERT_EQ(packets->size(), 50u) << "one second is fifty 20 ms packets";

    int error = OPUS_OK;
    OpusDecoder *decoder = opus_decoder_create(48000, 2, &error);
    ASSERT_EQ(error, OPUS_OK);
    std::vector<float> decoded;
    std::vector<float> pcm(AudioEncoder::FrameSamples * 2);
    for (const auto &packet : *packets)
    {
        const int samples = opus_decode_float(decoder, packet.data(), static_cast<opus_int32>(packet.size()),
                                              pcm.data(), static_cast<int>(AudioEncoder::FrameSamples), 0);
        ASSERT_EQ(samples, static_cast<int>(AudioEncoder::FrameSamples));
        decoded.insert(decoded.end(), pcm.begin(), pcm.end());
    }
    opus_decoder_destroy(decoder);
    // The last half second (past the codec's start-up) has the tone's energy: RMS 0.5 / sqrt(2)
    double squared = 0.0;
    const size_t from = decoded.size() / 2;
    for (size_t i = from; i < decoded.size(); ++i)
    {
        squared += static_cast<double>(decoded[i]) * decoded[i];
    }
    const double rms = std::sqrt(squared / static_cast<double>(decoded.size() - from));
    EXPECT_NEAR(rms, 0.5 / std::numbers::sqrt2, 0.05);
}

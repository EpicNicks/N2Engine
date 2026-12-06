// The remote play encoders (editor-server/remote-play; N2ENGINE_REMOTE_PLAY): each video codec encodes a moving test
// picture frame for frame, keyframes come when asked, and the VP9 and H.264 streams decode back (with libvpx's and
// OpenH264's own decoders) to the picture that went in. SVT-AV1 ships no decoder, so its stream is checked by its OBU
// structure. Opus packets decode back to the sound that went in.
#include "RemotePlayCodecs.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <opus/opus.h>
#include <vpx/vp8dx.h>
#include <vpx/vpx_decoder.h>
#include <wels/codec_api.h>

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
                const bool square = static_cast<int>(x) >= squareX && static_cast<int>(x) < squareX + 40 && y >= 60 && y < 100;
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

    /// PSNR of two luma planes (the decoder's with its stride against the source's)
    double LumaPsnr(const uint8_t *decoded, const int stride, const I420Picture &source)
    {
        double squared = 0.0;
        for (uint32_t y = 0; y < Height; ++y)
        {
            for (uint32_t x = 0; x < Width; ++x)
            {
                const double difference = static_cast<double>(decoded[static_cast<size_t>(y) * stride + x]) -
                                          source.Y()[static_cast<size_t>(y) * Width + x];
                squared += difference * difference;
            }
        }
        const double mse = squared / (static_cast<double>(Width) * Height);
        return mse <= 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
    }

    /// Encodes Frames frames, asking for a keyframe at frame 15; checks what every codec must do
    std::vector<EncodedFrame> EncodeAll(const VideoCodec codec)
    {
        auto encoder = CreateVideoEncoder(Small(codec));
        EXPECT_TRUE(encoder.has_value()) << (encoder ? "" : encoder.error());
        std::vector<EncodedFrame> frames;
        if (!encoder)
        {
            return frames;
        }
        size_t total = 0;
        for (int i = 0; i < Frames; ++i)
        {
            const auto picture = TestPicture(i);
            auto frame = (*encoder)->Encode(picture, i == 15);
            EXPECT_TRUE(frame.has_value()) << "frame " << i << ": " << (frame ? "" : frame.error());
            if (!frame)
            {
                return frames;
            }
            EXPECT_FALSE(frame->data.empty()) << "frame " << i << " came out empty: a frame in is a frame out";
            total += frame->data.size();
            frames.push_back(std::move(*frame));
        }
        EXPECT_TRUE(frames.front().keyframe) << "the first frame is a keyframe";
        EXPECT_TRUE(frames[15].keyframe) << "frame 15 was asked to be a keyframe";
        EXPECT_FALSE(frames[5].keyframe) << "frame 5 should be predicted, not a keyframe";
        const size_t raw = static_cast<size_t>(Width) * Height * 4 * Frames;
        EXPECT_LT(total, raw / 20) << "the stream (" << total << " bytes) should be far smaller than the raw frames";
        return frames;
    }
}

TEST(RemotePlayCodecsTest, CodecNamesRoundTrip)
{
    for (const VideoCodec codec : {VideoCodec::Vp9, VideoCodec::H264, VideoCodec::Av1})
    {
        EXPECT_EQ(ParseVideoCodec(VideoCodecName(codec)), codec);
    }
    EXPECT_FALSE(ParseVideoCodec("mjpeg").has_value());
    EXPECT_FALSE(ParseVideoCodec("VP9").has_value());
}

TEST(RemotePlayCodecsTest, SettingsOutOfRangeAreRefused)
{
    VideoSettings settings;
    EXPECT_FALSE(CheckVideoSettings(settings).has_value()) << "the defaults (960x540, 30 fps, 3 Mbit/s) are fine";
    settings.width = 961;
    EXPECT_TRUE(CheckVideoSettings(settings).has_value()) << "an odd width";
    settings.width = 8;
    EXPECT_TRUE(CheckVideoSettings(settings).has_value()) << "too small";
    settings = {};
    settings.fps = 0;
    EXPECT_TRUE(CheckVideoSettings(settings).has_value());
    settings = {};
    settings.bitrateKbps = 60000;
    EXPECT_TRUE(CheckVideoSettings(settings).has_value());
    settings = {};
    settings.threads = 0;
    EXPECT_TRUE(CheckVideoSettings(settings).has_value());
    settings = {};
    settings.height = 541;
    EXPECT_FALSE(CreateVideoEncoder(settings).has_value()) << "CreateVideoEncoder checks the settings too";
}

TEST(RemotePlayCodecsTest, RgbaToI420UsesBt601LimitedRange)
{
    // 2x2 blocks of white, black and red (BT.601 limited range: Y 235, 16 and 82; red's U 90 and V 240)
    const std::vector<uint8_t> rgba = {
        255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
        255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
    };
    I420Picture picture;
    RgbaToI420(rgba, 6, 2, picture);
    ASSERT_EQ(picture.bytes.size(), 6u * 2 * 3 / 2);
    EXPECT_EQ(picture.Y()[0], 235);
    EXPECT_EQ(picture.Y()[2], 16);
    EXPECT_EQ(picture.Y()[4], 82);
    EXPECT_EQ(picture.Y()[6 + 5], 82) << "the second row";
    EXPECT_EQ(picture.U()[0], 128);
    EXPECT_EQ(picture.V()[0], 128);
    EXPECT_EQ(picture.U()[1], 128);
    EXPECT_EQ(picture.V()[1], 128);
    EXPECT_EQ(picture.U()[2], 90) << "red";
    EXPECT_EQ(picture.V()[2], 240) << "red";
}

TEST(RemotePlayCodecsTest, AFrameOfTheWrongSizeIsRefused)
{
    for (const VideoCodec codec : {VideoCodec::Vp9, VideoCodec::H264, VideoCodec::Av1})
    {
        auto encoder = CreateVideoEncoder(Small(codec));
        ASSERT_TRUE(encoder.has_value()) << encoder.error();
        const std::vector<uint8_t> tooSmall(100);
        const auto frame = (*encoder)->Encode(tooSmall, false);
        ASSERT_FALSE(frame.has_value()) << VideoCodecName(codec);
        EXPECT_NE(frame.error().find("320x180"), std::string::npos) << frame.error();
    }
}

TEST(RemotePlayCodecsTest, Vp9DecodesBackToThePicture)
{
    const auto frames = EncodeAll(VideoCodec::Vp9);
    ASSERT_EQ(frames.size(), static_cast<size_t>(Frames));
    vpx_codec_ctx_t decoder{};
    ASSERT_EQ(vpx_codec_dec_init(&decoder, vpx_codec_vp9_dx(), nullptr, 0), VPX_CODEC_OK);
    I420Picture source;
    double worst = 99.0;
    for (int i = 0; i < Frames; ++i)
    {
        ASSERT_EQ(vpx_codec_decode(&decoder, frames[i].data.data(), static_cast<unsigned int>(frames[i].data.size()), nullptr, 0),
                  VPX_CODEC_OK)
            << "frame " << i << ": " << vpx_codec_error(&decoder);
        vpx_codec_iter_t iterator = nullptr;
        const vpx_image_t *image = vpx_codec_get_frame(&decoder, &iterator);
        ASSERT_NE(image, nullptr) << "frame " << i << " decoded to no picture";
        ASSERT_EQ(image->d_w, Width);
        ASSERT_EQ(image->d_h, Height);
        RgbaToI420(TestPicture(i), Width, Height, source);
        worst = std::min(worst, LumaPsnr(image->planes[VPX_PLANE_Y], image->stride[VPX_PLANE_Y], source));
    }
    vpx_codec_destroy(&decoder);
    EXPECT_GT(worst, 28.0) << "the worst frame's luma PSNR";
}

TEST(RemotePlayCodecsTest, H264DecodesBackToThePicture)
{
    const auto frames = EncodeAll(VideoCodec::H264);
    ASSERT_EQ(frames.size(), static_cast<size_t>(Frames));
    // Annex B: every access unit starts with a start code
    for (const auto &frame : frames)
    {
        ASSERT_GE(frame.data.size(), 4u);
        EXPECT_TRUE((frame.data[0] == 0 && frame.data[1] == 0 && frame.data[2] == 0 && frame.data[3] == 1) ||
                    (frame.data[0] == 0 && frame.data[1] == 0 && frame.data[2] == 1));
    }
    ISVCDecoder *decoder = nullptr;
    ASSERT_EQ(WelsCreateDecoder(&decoder), 0);
    SDecodingParam params{};
    params.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
    ASSERT_EQ(decoder->Initialize(&params), 0);
    I420Picture source;
    double worst = 99.0;
    int pictures = 0;
    for (int i = 0; i < Frames; ++i)
    {
        unsigned char *planes[3] = {};
        SBufferInfo info{};
        const DECODING_STATE state = decoder->DecodeFrameNoDelay(frames[i].data.data(), static_cast<int>(frames[i].data.size()),
                                                                 planes, &info);
        ASSERT_EQ(state, dsErrorFree) << "frame " << i;
        ASSERT_EQ(info.iBufferStatus, 1) << "frame " << i << " decoded to no picture";
        ++pictures;
        ASSERT_EQ(info.UsrData.sSystemBuffer.iWidth, static_cast<int>(Width));
        ASSERT_EQ(info.UsrData.sSystemBuffer.iHeight, static_cast<int>(Height));
        RgbaToI420(TestPicture(i), Width, Height, source);
        worst = std::min(worst, LumaPsnr(planes[0], info.UsrData.sSystemBuffer.iStride[0], source));
    }
    decoder->Uninitialize();
    WelsDestroyDecoder(decoder);
    EXPECT_EQ(pictures, Frames);
    EXPECT_GT(worst, 28.0) << "the worst frame's luma PSNR";
}

TEST(RemotePlayCodecsTest, Av1StreamIsWellFormedOpenBitstreamUnits)
{
    const auto frames = EncodeAll(VideoCodec::Av1);
    ASSERT_EQ(frames.size(), static_cast<size_t>(Frames));
    // Each access unit is a run of OBUs with sizes (AV1 section 5.3): a header byte (type in bits 3-6, extension and size
    // flags), an optional extension byte, then a LEB128 size. The first keyframe carries the sequence header (type 1)
    for (int i = 0; i < Frames; ++i)
    {
        const auto &data = frames[i].data;
        size_t offset = 0;
        bool sequenceHeader = false;
        bool frameData = false;
        while (offset < data.size())
        {
            const uint8_t header = data[offset++];
            ASSERT_EQ(header & 0x80, 0) << "the forbidden bit, frame " << i;
            const int type = (header >> 3) & 0x0F;
            ASSERT_NE(header & 0x02, 0) << "every OBU here has a size, frame " << i;
            if (header & 0x04)
            {
                ++offset;
            }
            uint64_t size = 0;
            for (int shift = 0; shift < 56; shift += 7)
            {
                ASSERT_LT(offset, data.size());
                const uint8_t byte = data[offset++];
                size |= static_cast<uint64_t>(byte & 0x7F) << shift;
                if ((byte & 0x80) == 0)
                {
                    break;
                }
            }
            ASSERT_LE(offset + size, data.size()) << "an OBU runs past the frame, frame " << i;
            offset += size;
            sequenceHeader = sequenceHeader || type == 1;
            frameData = frameData || type == 3 || type == 4 || type == 6;
        }
        EXPECT_EQ(offset, data.size()) << "frame " << i;
        EXPECT_TRUE(frameData) << "frame " << i << " carries no frame or tile data";
        if (i == 0)
        {
            EXPECT_TRUE(sequenceHeader) << "the first frame carries no sequence header";
        }
    }
}

TEST(RemotePlayCodecsTest, OpusPacketsDecodeBackToTheSound)
{
    auto encoder = AudioEncoder::Create(2, 96);
    ASSERT_TRUE(encoder.has_value()) << encoder.error();
    // One second of a 440 Hz tone in both channels, handed over in uneven pieces
    std::vector<float> tone(AudioEncoder::SampleRate * 2);
    for (size_t i = 0; i < tone.size() / 2; ++i)
    {
        const float value = 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 440.0 * i / AudioEncoder::SampleRate));
        tone[i * 2] = value;
        tone[i * 2 + 1] = value;
    }
    std::vector<std::vector<uint8_t>> packets;
    size_t offset = 0;
    for (const size_t piece : {1000u, 3333u, 17000u, 5u, 40000u, 9999u})
    {
        const size_t count = std::min(piece * 2, tone.size() - offset);
        auto out = (*encoder)->Encode(std::span<const float>(tone.data() + offset, count));
        ASSERT_TRUE(out.has_value()) << out.error();
        packets.insert(packets.end(), out->begin(), out->end());
        offset += count;
    }
    auto rest = (*encoder)->Encode(std::span<const float>(tone.data() + offset, tone.size() - offset));
    ASSERT_TRUE(rest.has_value()) << rest.error();
    packets.insert(packets.end(), rest->begin(), rest->end());
    EXPECT_EQ(packets.size(), 50u) << "a second is fifty 20 ms packets";

    int error = 0;
    OpusDecoder *decoder = opus_decoder_create(48000, 2, &error);
    ASSERT_EQ(error, OPUS_OK);
    std::vector<float> decoded;
    size_t bytes = 0;
    for (const auto &packet : packets)
    {
        ASSERT_FALSE(packet.empty());
        bytes += packet.size();
        std::vector<float> pcm(AudioEncoder::FrameSamples * 2);
        const int samples = opus_decode_float(decoder, packet.data(), static_cast<opus_int32>(packet.size()), pcm.data(),
                                              static_cast<int>(AudioEncoder::FrameSamples), 0);
        ASSERT_EQ(samples, static_cast<int>(AudioEncoder::FrameSamples));
        decoded.insert(decoded.end(), pcm.begin(), pcm.end());
    }
    opus_decoder_destroy(decoder);
    EXPECT_LT(bytes * 8, 160000u) << "about 96 kbit/s, far under raw PCM's 3 Mbit/s";
    // The second half's loudness matches the tone's (0.5 amplitude: RMS about 0.354)
    double squares = 0.0;
    const size_t half = decoded.size() / 2;
    for (size_t i = half; i < decoded.size(); ++i)
    {
        squares += static_cast<double>(decoded[i]) * decoded[i];
    }
    const double rms = std::sqrt(squares / static_cast<double>(decoded.size() - half));
    EXPECT_NEAR(rms, 0.354, 0.05);
}

TEST(RemotePlayCodecsTest, OpusRefusesWhatItCannotTake)
{
    EXPECT_FALSE(AudioEncoder::Create(3, 96).has_value());
    EXPECT_FALSE(AudioEncoder::Create(2, 4).has_value());
    EXPECT_TRUE(AudioEncoder::Create(1, 64).has_value());
}

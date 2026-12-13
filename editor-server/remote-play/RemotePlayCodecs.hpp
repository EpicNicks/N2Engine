#pragma once

// Remote Play's encoders (frontend issue #105; orchestrator/proposals/remote-play-105.md): the play host draws its frames
// as RGBA8 and its sound as float PCM; these turn them into a video stream (VP9, H.264 or AV1, the user's choice per
// session) and Opus packets for an editor on another machine, which decodes them with WebCodecs. Built only with
// N2ENGINE_REMOTE_PLAY (cmake/remote-play): no codec type reaches this header.

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace N2Engine::RemotePlay
{
    enum class VideoCodec
    {
        Vp9,  // libvpx, realtime: the default (royalty-free; measured best for its CPU)
        H264, // OpenH264 (Linux) or Media Foundation (Windows), baseline, Annex B
        Av1,  // SVT-AV1, real-time low-delay mode
    };

    /// "vp9", "h264" or "av1", as the protocol and the editor name them; nothing for anything else
    std::optional<VideoCodec> ParseVideoCodec(std::string_view name);
    std::string_view VideoCodecName(VideoCodec codec);

    struct VideoSettings
    {
        VideoCodec codec = VideoCodec::Vp9; // Windows builds encode H264 only
        uint32_t width = 960;  // even, 16 to 4096
        uint32_t height = 540; // even, 16 to 4096
        uint32_t fps = 30;     // 1 to 120
        uint32_t bitrateKbps = 3000; // 100 to 50000: the target; real-time rate control keeps near it
        uint32_t keyframeInterval = 120; // frames between keyframes, besides the ones asked for
        uint32_t threads = 1;  // encoder threads, 1 to 16
    };

    /// Why the settings can't be encoded, or nothing when they can
    std::optional<std::string> CheckVideoSettings(const VideoSettings &settings);

    struct EncodedFrame
    {
        std::vector<uint8_t> data; // one access unit (VP9 superframe, H.264 Annex B NAL units, AV1 OBUs); empty: skipped
        bool keyframe = false;
    };

    class VideoEncoder
    {
    public:
        virtual ~VideoEncoder() = default;
        /// rgba is width * height * 4 bytes, top row first (RenderFrame's layout). forceKeyframe makes this frame a
        /// keyframe (a client joined or lost a packet). The answer is this frame's bytes: every encoder here runs with no
        /// lookahead, so a frame in is a frame out
        virtual std::expected<EncodedFrame, std::string> Encode(std::span<const uint8_t> rgba, bool forceKeyframe) = 0;
        [[nodiscard]] virtual const VideoSettings &Settings() const = 0;
        /// Which encoder this is, for the log (Media Foundation names the one it chose); empty when there is nothing to add
        [[nodiscard]] virtual std::string Implementation() const { return {}; }
    };

    std::expected<std::unique_ptr<VideoEncoder>, std::string> CreateVideoEncoder(const VideoSettings &settings);

    /// The codecs this build encodes: VP9, H.264 and AV1 on Linux (libvpx, OpenH264, SVT-AV1); H.264 alone on Windows
    std::vector<VideoCodec> AvailableVideoCodecs();

#ifdef _WIN32
    /// H.264 through Media Foundation (RemotePlayMediaFoundation.cpp): the GPU's hardware encoder when the system has
    /// one, else Microsoft's software encoder. Baseline profile, no B-frames, low-latency mode, CBR; Annex B, with the
    /// sequence and picture parameter sets before every keyframe. settings were checked by CreateVideoEncoder
    std::expected<std::unique_ptr<VideoEncoder>, std::string> CreateMediaFoundationH264Encoder(const VideoSettings &settings);
#endif

    /// One I420 picture in one buffer: Y (width * height), then U and V (width/2 * height/2 each)
    struct I420Picture
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> bytes;
        [[nodiscard]] uint8_t *Y() { return bytes.data(); }
        [[nodiscard]] uint8_t *U() { return bytes.data() + static_cast<size_t>(width) * height; }
        [[nodiscard]] uint8_t *V() { return U() + static_cast<size_t>(width / 2) * (height / 2); }
        [[nodiscard]] const uint8_t *Y() const { return bytes.data(); }
        [[nodiscard]] const uint8_t *U() const { return bytes.data() + static_cast<size_t>(width) * height; }
        [[nodiscard]] const uint8_t *V() const { return U() + static_cast<size_t>(width / 2) * (height / 2); }
    };

    /// RGBA8 (alpha ignored) to I420 in BT.601 limited range, each chroma sample the average of its 2x2 block.
    /// width and height must be even; out is resized to fit
    void RgbaToI420(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, I420Picture &out);

    /// Opus for the game's sound: 48 kHz, 1 or 2 channels, 20 ms packets
    class AudioEncoder
    {
    public:
        static constexpr uint32_t SampleRate = 48000;
        static constexpr uint32_t FrameSamples = 960; // 20 ms a packet, per channel

        static std::expected<std::unique_ptr<AudioEncoder>, std::string> Create(uint32_t channels, uint32_t bitrateKbps);
        ~AudioEncoder();
        AudioEncoder(const AudioEncoder &) = delete;
        AudioEncoder &operator=(const AudioEncoder &) = delete;

        /// Interleaved float samples (-1 to 1) at 48 kHz, any count; whole 20 ms packets come out, the rest waits for the
        /// next call
        std::expected<std::vector<std::vector<uint8_t>>, std::string> Encode(std::span<const float> interleaved);
        [[nodiscard]] uint32_t Channels() const { return _channels; }

    private:
        AudioEncoder() = default;
        struct OpusEncoderDeleter
        {
            void operator()(void *encoder) const;
        };
        std::unique_ptr<void, OpusEncoderDeleter> _encoder;
        uint32_t _channels = 2;
        std::vector<float> _pending;
    };
}

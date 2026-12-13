#include "RemotePlayCodecs.hpp"

#include <algorithm>
#include <format>

#include <opus/opus.h>
#if N2_REMOTE_PLAY_LIBRARY_CODECS
#include <svt-av1/EbSvtAv1Enc.h>
#include <vpx/vp8cx.h>
#include <vpx/vpx_encoder.h>
#include <wels/codec_api.h>
#endif

namespace N2Engine::RemotePlay
{
    std::optional<VideoCodec> ParseVideoCodec(const std::string_view name)
    {
        if (name == "vp9")
        {
            return VideoCodec::Vp9;
        }
        if (name == "h264")
        {
            return VideoCodec::H264;
        }
        if (name == "av1")
        {
            return VideoCodec::Av1;
        }
        return std::nullopt;
    }

    std::string_view VideoCodecName(const VideoCodec codec)
    {
        switch (codec)
        {
        case VideoCodec::Vp9:
            return "vp9";
        case VideoCodec::H264:
            return "h264";
        case VideoCodec::Av1:
            return "av1";
        }
        return "vp9";
    }

    std::optional<std::string> CheckVideoSettings(const VideoSettings &settings)
    {
        const auto side = [](const uint32_t value) { return value >= 16 && value <= 4096 && value % 2 == 0; };
        if (!side(settings.width) || !side(settings.height))
        {
            return std::format("The picture must be 16 to 4096 pixels a side, in even numbers (got {}x{})", settings.width,
                               settings.height);
        }
        if (settings.fps < 1 || settings.fps > 120)
        {
            return std::format("The frame rate must be 1 to 120 (got {})", settings.fps);
        }
        if (settings.bitrateKbps < 100 || settings.bitrateKbps > 50000)
        {
            return std::format("The bit rate must be 100 to 50000 kbit/s (got {})", settings.bitrateKbps);
        }
        if (settings.keyframeInterval < 1 || settings.keyframeInterval > 10000)
        {
            return std::format("The keyframe interval must be 1 to 10000 frames (got {})", settings.keyframeInterval);
        }
        if (settings.threads < 1 || settings.threads > 16)
        {
            return std::format("The encoder threads must be 1 to 16 (got {})", settings.threads);
        }
        return std::nullopt;
    }

    void RgbaToI420(const std::span<const uint8_t> rgba, const uint32_t width, const uint32_t height, I420Picture &out)
    {
        out.width = width;
        out.height = height;
        out.bytes.resize(static_cast<size_t>(width) * height * 3 / 2);
        uint8_t *const y = out.Y();
        uint8_t *const u = out.U();
        uint8_t *const v = out.V();
        const auto luma = [](const int r, const int g, const int b)
        { return static_cast<uint8_t>(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16); };
        for (uint32_t row = 0; row < height; row += 2)
        {
            for (uint32_t column = 0; column < width; column += 2)
            {
                int sumR = 0;
                int sumG = 0;
                int sumB = 0;
                for (uint32_t dy = 0; dy < 2; ++dy)
                {
                    for (uint32_t dx = 0; dx < 2; ++dx)
                    {
                        const size_t pixel = (static_cast<size_t>(row + dy) * width + column + dx) * 4;
                        const int r = rgba[pixel];
                        const int g = rgba[pixel + 1];
                        const int b = rgba[pixel + 2];
                        y[static_cast<size_t>(row + dy) * width + column + dx] = luma(r, g, b);
                        sumR += r;
                        sumG += g;
                        sumB += b;
                    }
                }
                const int r = (sumR + 2) / 4;
                const int g = (sumG + 2) / 4;
                const int b = (sumB + 2) / 4;
                const size_t chroma = static_cast<size_t>(row / 2) * (width / 2) + column / 2;
                u[chroma] = static_cast<uint8_t>(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
                v[chroma] = static_cast<uint8_t>(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
            }
        }
    }

#if N2_REMOTE_PLAY_LIBRARY_CODECS
    namespace
    {
        bool RgbaFits(const std::span<const uint8_t> rgba, const VideoSettings &settings)
        {
            return rgba.size() == static_cast<size_t>(settings.width) * settings.height * 4;
        }

        std::string WrongSize(const std::span<const uint8_t> rgba, const VideoSettings &settings)
        {
            return std::format("The frame has {} bytes; {}x{} RGBA is {}", rgba.size(), settings.width, settings.height,
                               static_cast<size_t>(settings.width) * settings.height * 4);
        }

        // ---- VP9: libvpx, one-pass real-time CBR, no lookahead ----
        class Vp9Encoder final : public VideoEncoder
        {
        public:
            explicit Vp9Encoder(const VideoSettings &settings) : _settings(settings) {}

            ~Vp9Encoder() override
            {
                if (_open)
                {
                    vpx_codec_destroy(&_codec);
                }
            }

            std::optional<std::string> Open()
            {
                vpx_codec_enc_cfg_t config{};
                if (vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &config, 0) != VPX_CODEC_OK)
                {
                    return "libvpx has no default VP9 configuration";
                }
                config.g_w = _settings.width;
                config.g_h = _settings.height;
                config.g_timebase = {1, static_cast<int>(_settings.fps)};
                config.g_threads = _settings.threads;
                config.g_lag_in_frames = 0;
                config.g_pass = VPX_RC_ONE_PASS;
                config.g_error_resilient = 0;
                config.rc_end_usage = VPX_CBR;
                config.rc_target_bitrate = _settings.bitrateKbps;
                config.rc_min_quantizer = 2;
                config.rc_max_quantizer = 52;
                config.rc_undershoot_pct = 50;
                config.rc_overshoot_pct = 50;
                config.rc_buf_sz = 1000;
                config.rc_buf_initial_sz = 600;
                config.rc_buf_optimal_sz = 600;
                config.kf_mode = VPX_KF_AUTO;
                config.kf_min_dist = 0;
                config.kf_max_dist = _settings.keyframeInterval;
                if (vpx_codec_enc_init(&_codec, vpx_codec_vp9_cx(), &config, 0) != VPX_CODEC_OK)
                {
                    return std::format("libvpx couldn't start a VP9 encoder: {}", vpx_codec_error(&_codec));
                }
                _open = true;
                // The real-time speed the measurement used (cpu-used 8), cyclic-refresh adaptive quantization (the
                // real-time mode's), rows on several threads when there are threads
                int tileColumns = 0;
                while ((1u << (tileColumns + 1)) <= _settings.threads && tileColumns < 4)
                {
                    ++tileColumns;
                }
                vpx_codec_control(&_codec, VP8E_SET_CPUUSED, 8);
                vpx_codec_control(&_codec, VP9E_SET_AQ_MODE, 3);
                vpx_codec_control(&_codec, VP9E_SET_ROW_MT, _settings.threads > 1 ? 1 : 0);
                vpx_codec_control(&_codec, VP9E_SET_TILE_COLUMNS, tileColumns);
                return std::nullopt;
            }

            std::expected<EncodedFrame, std::string> Encode(const std::span<const uint8_t> rgba, const bool forceKeyframe) override
            {
                if (!RgbaFits(rgba, _settings))
                {
                    return std::unexpected(WrongSize(rgba, _settings));
                }
                RgbaToI420(rgba, _settings.width, _settings.height, _picture);
                vpx_image_t image{};
                vpx_img_wrap(&image, VPX_IMG_FMT_I420, _settings.width, _settings.height, 1, _picture.bytes.data());
                const vpx_enc_frame_flags_t flags = forceKeyframe ? VPX_EFLAG_FORCE_KF : 0;
                if (vpx_codec_encode(&_codec, &image, _pts++, 1, flags, VPX_DL_REALTIME) != VPX_CODEC_OK)
                {
                    return std::unexpected(std::format("VP9 encoding failed: {}", vpx_codec_error(&_codec)));
                }
                EncodedFrame frame;
                vpx_codec_iter_t iterator = nullptr;
                while (const vpx_codec_cx_pkt_t *packet = vpx_codec_get_cx_data(&_codec, &iterator))
                {
                    if (packet->kind != VPX_CODEC_CX_FRAME_PKT)
                    {
                        continue;
                    }
                    const auto *bytes = static_cast<const uint8_t *>(packet->data.frame.buf);
                    frame.data.insert(frame.data.end(), bytes, bytes + packet->data.frame.sz);
                    frame.keyframe = frame.keyframe || (packet->data.frame.flags & VPX_FRAME_IS_KEY) != 0;
                }
                return frame;
            }

            [[nodiscard]] const VideoSettings &Settings() const override { return _settings; }

        private:
            VideoSettings _settings;
            vpx_codec_ctx_t _codec{};
            bool _open = false;
            vpx_codec_pts_t _pts = 0;
            I420Picture _picture;
        };

        // ---- H.264: OpenH264, real-time camera mode, constrained baseline, Annex B ----
        class H264Encoder final : public VideoEncoder
        {
        public:
            explicit H264Encoder(const VideoSettings &settings) : _settings(settings) {}

            ~H264Encoder() override
            {
                if (_encoder != nullptr)
                {
                    if (_initialized)
                    {
                        _encoder->Uninitialize();
                    }
                    WelsDestroySVCEncoder(_encoder);
                }
            }

            std::optional<std::string> Open()
            {
                if (WelsCreateSVCEncoder(&_encoder) != 0 || _encoder == nullptr)
                {
                    _encoder = nullptr;
                    return "OpenH264 couldn't create an encoder";
                }
                SEncParamExt params{};
                _encoder->GetDefaultParams(&params);
                const int bitsPerSecond = static_cast<int>(_settings.bitrateKbps) * 1000;
                params.iUsageType = CAMERA_VIDEO_REAL_TIME;
                params.iPicWidth = static_cast<int>(_settings.width);
                params.iPicHeight = static_cast<int>(_settings.height);
                params.iTargetBitrate = bitsPerSecond;
                params.iMaxBitrate = bitsPerSecond * 3 / 2;
                params.iRCMode = RC_BITRATE_MODE;
                params.fMaxFrameRate = static_cast<float>(_settings.fps);
                params.uiIntraPeriod = _settings.keyframeInterval;
                params.iMultipleThreadIdc = static_cast<unsigned short>(_settings.threads);
                params.bEnableFrameSkip = false; // a frame in is a frame out; the rate control may overshoot instead
                params.iEntropyCodingModeFlag = 0; // CAVLC: constrained baseline, which every decoder has
                params.iSpatialLayerNum = 1;
                params.iTemporalLayerNum = 1;
                SSpatialLayerConfig &layer = params.sSpatialLayers[0];
                layer.iVideoWidth = params.iPicWidth;
                layer.iVideoHeight = params.iPicHeight;
                layer.fFrameRate = params.fMaxFrameRate;
                layer.iSpatialBitrate = bitsPerSecond;
                layer.iMaxSpatialBitrate = bitsPerSecond * 3 / 2;
                layer.uiProfileIdc = PRO_BASELINE;
                layer.sSliceArgument.uiSliceMode = SM_SINGLE_SLICE;
                if (_encoder->InitializeExt(&params) != cmResultSuccess)
                {
                    return "OpenH264 refused the settings";
                }
                _initialized = true;
                int format = videoFormatI420;
                _encoder->SetOption(ENCODER_OPTION_DATAFORMAT, &format);
                int traceLevel = WELS_LOG_ERROR;
                _encoder->SetOption(ENCODER_OPTION_TRACE_LEVEL, &traceLevel);
                return std::nullopt;
            }

            std::expected<EncodedFrame, std::string> Encode(const std::span<const uint8_t> rgba, const bool forceKeyframe) override
            {
                if (!RgbaFits(rgba, _settings))
                {
                    return std::unexpected(WrongSize(rgba, _settings));
                }
                RgbaToI420(rgba, _settings.width, _settings.height, _picture);
                SSourcePicture source{};
                source.iColorFormat = videoFormatI420;
                source.iPicWidth = static_cast<int>(_settings.width);
                source.iPicHeight = static_cast<int>(_settings.height);
                source.iStride[0] = static_cast<int>(_settings.width);
                source.iStride[1] = static_cast<int>(_settings.width / 2);
                source.iStride[2] = static_cast<int>(_settings.width / 2);
                source.pData[0] = _picture.Y();
                source.pData[1] = _picture.U();
                source.pData[2] = _picture.V();
                source.uiTimeStamp = static_cast<long long>(_frames * 1000 / _settings.fps);
                ++_frames;
                if (forceKeyframe)
                {
                    _encoder->ForceIntraFrame(true);
                }
                SFrameBSInfo info{};
                if (_encoder->EncodeFrame(&source, &info) != cmResultSuccess)
                {
                    return std::unexpected("H.264 encoding failed");
                }
                EncodedFrame frame;
                if (info.eFrameType == videoFrameTypeSkip || info.eFrameType == videoFrameTypeInvalid)
                {
                    return frame;
                }
                for (int i = 0; i < info.iLayerNum; ++i)
                {
                    const SLayerBSInfo &layer = info.sLayerInfo[i];
                    size_t size = 0;
                    for (int nal = 0; nal < layer.iNalCount; ++nal)
                    {
                        size += static_cast<size_t>(layer.pNalLengthInByte[nal]);
                    }
                    frame.data.insert(frame.data.end(), layer.pBsBuf, layer.pBsBuf + size);
                }
                frame.keyframe = info.eFrameType == videoFrameTypeIDR;
                return frame;
            }

            [[nodiscard]] const VideoSettings &Settings() const override { return _settings; }

        private:
            VideoSettings _settings;
            ISVCEncoder *_encoder = nullptr;
            bool _initialized = false;
            uint64_t _frames = 0;
            I420Picture _picture;
        };

        // ---- AV1: SVT-AV1, real-time low-delay CBR ----
        class Av1Encoder final : public VideoEncoder
        {
        public:
            explicit Av1Encoder(const VideoSettings &settings) : _settings(settings) {}

            ~Av1Encoder() override
            {
                if (_handle == nullptr)
                {
                    return;
                }
                if (_initialized)
                {
                    // End of stream, then take back what the library still holds before it goes
                    EbBufferHeaderType end{};
                    end.size = sizeof(EbBufferHeaderType);
                    end.flags = EB_BUFFERFLAG_EOS;
                    end.pic_type = EB_AV1_INVALID_PICTURE;
                    if (svt_av1_enc_send_picture(_handle, &end) == EB_ErrorNone)
                    {
                        for (int i = 0; i < 1000; ++i)
                        {
                            EbBufferHeaderType *packet = nullptr;
                            if (svt_av1_enc_get_packet(_handle, &packet, 1) != EB_ErrorNone || packet == nullptr)
                            {
                                break;
                            }
                            const bool last = (packet->flags & EB_BUFFERFLAG_EOS) != 0;
                            svt_av1_enc_release_out_buffer(&packet);
                            if (last)
                            {
                                break;
                            }
                        }
                    }
                    svt_av1_enc_deinit(_handle);
                }
                svt_av1_enc_deinit_handle(_handle);
            }

            std::optional<std::string> Open()
            {
                EbSvtAv1EncConfiguration config{};
                if (svt_av1_enc_init_handle(&_handle, &config) != EB_ErrorNone || _handle == nullptr)
                {
                    _handle = nullptr;
                    return "SVT-AV1 couldn't create an encoder";
                }
                config.source_width = _settings.width;
                config.source_height = _settings.height;
                config.frame_rate_numerator = _settings.fps;
                config.frame_rate_denominator = 1;
                config.encoder_bit_depth = 8;
                config.encoder_color_format = EB_YUV420;
                config.pred_structure = LOW_DELAY;
                config.rtc = true;
                config.enc_mode = 12; // the preset the measurement used
                config.rate_control_mode = SVT_AV1_RC_MODE_CBR;
                config.target_bit_rate = _settings.bitrateKbps * 1000;
                config.intra_period_length = static_cast<int32_t>(_settings.keyframeInterval);
                config.level_of_parallelism = _settings.threads;
                config.force_key_frames = true; // a picture marked as a key picture becomes one
                if (svt_av1_enc_set_parameter(_handle, &config) != EB_ErrorNone)
                {
                    return "SVT-AV1 refused the settings";
                }
                if (svt_av1_enc_init(_handle) != EB_ErrorNone)
                {
                    return "SVT-AV1 couldn't start";
                }
                _initialized = true;
                return std::nullopt;
            }

            std::expected<EncodedFrame, std::string> Encode(const std::span<const uint8_t> rgba, const bool forceKeyframe) override
            {
                if (!RgbaFits(rgba, _settings))
                {
                    return std::unexpected(WrongSize(rgba, _settings));
                }
                RgbaToI420(rgba, _settings.width, _settings.height, _picture);
                EbSvtIOFormat planes{};
                planes.luma = _picture.Y();
                planes.cb = _picture.U();
                planes.cr = _picture.V();
                planes.y_stride = _settings.width;
                planes.cb_stride = _settings.width / 2;
                planes.cr_stride = _settings.width / 2;
                EbBufferHeaderType input{};
                input.size = sizeof(EbBufferHeaderType);
                input.p_buffer = reinterpret_cast<uint8_t *>(&planes);
                input.n_filled_len = static_cast<uint32_t>(_picture.bytes.size());
                input.n_alloc_len = input.n_filled_len;
                input.pts = _pts++;
                input.pic_type = forceKeyframe ? EB_AV1_KEY_PICTURE : EB_AV1_INVALID_PICTURE;
                if (svt_av1_enc_send_picture(_handle, &input) != EB_ErrorNone)
                {
                    return std::unexpected("SVT-AV1 didn't take the picture");
                }
                // Low delay: this waits for the picture's own packet
                EbBufferHeaderType *packet = nullptr;
                const EbErrorType got = svt_av1_enc_get_packet(_handle, &packet, 0);
                EncodedFrame frame;
                if (got == EB_NoErrorEmptyQueue || packet == nullptr)
                {
                    return frame;
                }
                if (got != EB_ErrorNone)
                {
                    return std::unexpected("AV1 encoding failed");
                }
                frame.data.assign(packet->p_buffer, packet->p_buffer + packet->n_filled_len);
                frame.keyframe = packet->pic_type == EB_AV1_KEY_PICTURE || packet->pic_type == EB_AV1_INTRA_ONLY_PICTURE;
                svt_av1_enc_release_out_buffer(&packet);
                return frame;
            }

            [[nodiscard]] const VideoSettings &Settings() const override { return _settings; }

        private:
            VideoSettings _settings;
            EbComponentType *_handle = nullptr;
            bool _initialized = false;
            int64_t _pts = 0;
            I420Picture _picture;
        };

        template <typename Encoder>
        std::expected<std::unique_ptr<VideoEncoder>, std::string> Open(const VideoSettings &settings)
        {
            auto encoder = std::make_unique<Encoder>(settings);
            if (const auto error = encoder->Open())
            {
                return std::unexpected(*error);
            }
            return encoder;
        }
    }

    std::expected<std::unique_ptr<VideoEncoder>, std::string> CreateVideoEncoder(const VideoSettings &settings)
    {
        if (const auto problem = CheckVideoSettings(settings))
        {
            return std::unexpected(*problem);
        }
        switch (settings.codec)
        {
        case VideoCodec::Vp9:
            return Open<Vp9Encoder>(settings);
        case VideoCodec::H264:
            return Open<H264Encoder>(settings);
        case VideoCodec::Av1:
            return Open<Av1Encoder>(settings);
        }
        return std::unexpected("Unknown codec");
    }
#elif defined(_WIN32)
    std::expected<std::unique_ptr<VideoEncoder>, std::string> CreateVideoEncoder(const VideoSettings &settings)
    {
        if (const auto problem = CheckVideoSettings(settings))
        {
            return std::unexpected(*problem);
        }
        if (settings.codec != VideoCodec::H264)
        {
            return std::unexpected(std::format("{} isn't in this build: a Windows host encodes h264 only (Media "
                                               "Foundation)", VideoCodecName(settings.codec)));
        }
        return CreateMediaFoundationH264Encoder(settings);
    }
#else
#error "N2ENGINE_REMOTE_PLAY: no video encoders for this platform"
#endif

    std::vector<VideoCodec> AvailableVideoCodecs()
    {
#if N2_REMOTE_PLAY_LIBRARY_CODECS
        return {VideoCodec::Vp9, VideoCodec::H264, VideoCodec::Av1};
#else
        return {VideoCodec::H264};
#endif
    }

    // ---- Opus ----

    void AudioEncoder::OpusEncoderDeleter::operator()(void *encoder) const
    {
        opus_encoder_destroy(static_cast<OpusEncoder *>(encoder));
    }

    AudioEncoder::~AudioEncoder() = default;

    std::expected<std::unique_ptr<AudioEncoder>, std::string> AudioEncoder::Create(const uint32_t channels,
                                                                                   const uint32_t bitrateKbps)
    {
        if (channels != 1 && channels != 2)
        {
            return std::unexpected(std::format("Opus takes 1 or 2 channels here (got {})", channels));
        }
        if (bitrateKbps < 16 || bitrateKbps > 510)
        {
            return std::unexpected(std::format("The audio bit rate must be 16 to 510 kbit/s (got {})", bitrateKbps));
        }
        int error = OPUS_OK;
        OpusEncoder *raw = opus_encoder_create(static_cast<opus_int32>(SampleRate), static_cast<int>(channels),
                                               OPUS_APPLICATION_AUDIO, &error);
        if (raw == nullptr || error != OPUS_OK)
        {
            return std::unexpected(std::format("Opus couldn't start an encoder: {}", opus_strerror(error)));
        }
        std::unique_ptr<AudioEncoder> encoder(new AudioEncoder());
        encoder->_encoder.reset(raw);
        encoder->_channels = channels;
        opus_encoder_ctl(raw, OPUS_SET_BITRATE(static_cast<opus_int32>(bitrateKbps) * 1000));
        return encoder;
    }

    std::expected<std::vector<std::vector<uint8_t>>, std::string> AudioEncoder::Encode(const std::span<const float> interleaved)
    {
        _pending.insert(_pending.end(), interleaved.begin(), interleaved.end());
        std::vector<std::vector<uint8_t>> packets;
        const size_t packetSamples = static_cast<size_t>(FrameSamples) * _channels;
        size_t offset = 0;
        auto *encoder = static_cast<OpusEncoder *>(_encoder.get());
        while (_pending.size() - offset >= packetSamples)
        {
            std::vector<uint8_t> packet(4000);
            const opus_int32 size = opus_encode_float(encoder, _pending.data() + offset, static_cast<int>(FrameSamples),
                                                      packet.data(), static_cast<opus_int32>(packet.size()));
            if (size < 0)
            {
                return std::unexpected(std::format("Opus encoding failed: {}", opus_strerror(size)));
            }
            packet.resize(static_cast<size_t>(size));
            packets.push_back(std::move(packet));
            offset += packetSamples;
        }
        _pending.erase(_pending.begin(), _pending.begin() + static_cast<std::ptrdiff_t>(offset));
        return packets;
    }
}

#include "editor-server/PlayStream.hpp"

// The one file here that knows the codecs: n2_remote_play with N2ENGINE_REMOTE_PLAY (cmake/remote-play), nothing without

#ifdef N2ENGINE_REMOTE_PLAY
#include "RemotePlayCodecs.hpp"
#include "editor-server/ServerLog.hpp"

#include <algorithm>
#include <thread>
#include <utility>
#endif

namespace N2Engine::Editor
{
#ifdef N2ENGINE_REMOTE_PLAY
    namespace
    {
        class CodecEncoder final : public PlayStreamEncoder
        {
        public:
            CodecEncoder(std::unique_ptr<RemotePlay::VideoEncoder> video, std::unique_ptr<RemotePlay::AudioEncoder> audio)
                : _video(std::move(video)), _audio(std::move(audio))
            {
            }

            std::expected<PlayStreamVideoFrame, std::string> EncodeVideo(const std::span<const uint8_t> rgba,
                                                                         const bool forceKeyframe) override
            {
                auto frame = _video->Encode(rgba, forceKeyframe);
                if (!frame)
                {
                    return std::unexpected(frame.error());
                }
                return PlayStreamVideoFrame{std::move(frame->data), frame->keyframe};
            }

            std::expected<std::vector<std::vector<uint8_t>>, std::string> EncodeAudio(
                const std::span<const float> interleaved) override
            {
                if (!_audio)
                {
                    return std::vector<std::vector<uint8_t>>{};
                }
                return _audio->Encode(interleaved);
            }

        private:
            std::unique_ptr<RemotePlay::VideoEncoder> _video;
            std::unique_ptr<RemotePlay::AudioEncoder> _audio;
        };
    }

    bool IsPlayStreamAvailable()
    {
        return true;
    }

    std::expected<std::unique_ptr<PlayStreamEncoder>, std::string> CreatePlayStreamEncoder(const PlayStreamConfig &config)
    {
        const auto codec = RemotePlay::ParseVideoCodec(config.codec);
        if (!codec)
        {
            return std::unexpected("Unknown video codec: " + config.codec);
        }
        RemotePlay::VideoSettings settings;
        settings.codec = *codec;
        settings.width = config.width;
        settings.height = config.height;
        settings.fps = config.fps;
        settings.bitrateKbps = config.bitrateKbps;
        // A keyframe every four seconds, besides the ones asked for
        settings.keyframeInterval = config.fps * 4;
        // The game and its renderer need cores too: the encoder takes at most two, and one on a small host
        settings.threads = std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 2u);
        auto video = RemotePlay::CreateVideoEncoder(settings);
        if (!video)
        {
            return std::unexpected(video.error());
        }
        if (const std::string implementation = (*video)->Implementation(); !implementation.empty())
        {
            ServerLog::Info("The stream's video encoder: " + implementation);
        }
        std::unique_ptr<RemotePlay::AudioEncoder> audio;
        if (config.audioChannels > 0)
        {
            auto created = RemotePlay::AudioEncoder::Create(config.audioChannels, 96);
            if (!created)
            {
                return std::unexpected(created.error());
            }
            audio = std::move(*created);
        }
        return std::make_unique<CodecEncoder>(std::move(*video), std::move(audio));
    }
#else
    bool IsPlayStreamAvailable()
    {
        return false;
    }

    std::expected<std::unique_ptr<PlayStreamEncoder>, std::string> CreatePlayStreamEncoder(const PlayStreamConfig &)
    {
        return std::unexpected("this build has no remote play encoders (configure it with -DN2ENGINE_REMOTE_PLAY=ON)");
    }
#endif
}

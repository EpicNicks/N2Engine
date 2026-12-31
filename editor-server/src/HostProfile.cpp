#include "editor-server/HostProfile.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>
#include <utility>

#include <nlohmann/json.hpp>

namespace N2Engine::Editor
{
    using Diagnostics::ProfileRequest;
    using Diagnostics::ProfileState;

    HostProfile::HostProfile(Diagnostics::ProfileRecorder &recorder, Describe describe)
        : _recorder(recorder), _describe(std::move(describe))
    {
    }

    HostProfile::~HostProfile()
    {
        if (_ours)
        {
            _recorder.Discard();
        }
    }

    std::expected<ProfileRequest, std::string> HostProfile::ParseOptions(const nlohmann::json &options)
    {
        if (!options.is_object())
        {
            return std::unexpected("options must be a JSON object");
        }
        ProfileRequest request;
        for (const auto &[key, value] : options.items())
        {
            const auto number = [&](const double least, const double most, const bool whole) -> std::optional<double>
            {
                if (!value.is_number())
                {
                    return std::nullopt;
                }
                const double given = value.get<double>();
                // Written so that NaN fails
                return given >= least && given <= most && (!whole || std::floor(given) == given) ? std::optional(given)
                                                                                                 : std::nullopt;
            };
            const auto needs = [&key](const std::string_view what)
            {
                return std::unexpected(std::format("options.{} needs {}", key, what));
            };
            if (key == "level")
            {
                const auto level = value.is_string() ? Profiling::ReadLevel(value.get<std::string>()) : std::nullopt;
                if (!level)
                {
                    return needs("\"summary\", \"detailed\" or \"functions\"");
                }
                request.level = *level;
            }
            else if (key == "warmupFrames" || key == "frames" || key == "framesBefore")
            {
                const auto frames = number(0, 1'000'000, true);
                if (!frames)
                {
                    return needs("a whole number from 0 to 1000000");
                }
                (key == "frames" ? request.frames : key == "framesBefore" ? request.framesBefore : request.warmupFrames) =
                    static_cast<std::uint32_t>(*frames);
            }
            else if (key == "seconds")
            {
                const auto seconds = number(0, 3600, false);
                if (!seconds)
                {
                    return needs("a number from 0 to 3600");
                }
                request.seconds = *seconds;
            }
            else if (key == "slowerThanMs")
            {
                const auto milliseconds = number(0, 60'000, false);
                if (!milliseconds)
                {
                    return needs("a number from 0 to 60000");
                }
                request.slowerThanMs = *milliseconds;
            }
            else if (key == "memoryMb")
            {
                const auto megabytes = number(1, MaxMemoryMb, true);
                if (!megabytes)
                {
                    return needs(std::format("a whole number from 1 to {}", MaxMemoryMb));
                }
                request.mainEvents = (static_cast<std::size_t>(*megabytes) << 20) / sizeof(Profiling::RawEvent);
                request.threadEvents = request.mainEvents / 8;
            }
            else
            {
                return std::unexpected("options has a member this host does not know");
            }
        }
        return request;
    }

    std::string HostProfile::Start(const nlohmann::json &options)
    {
        const auto request = ParseOptions(options);
        if (!request)
        {
            return request.error();
        }
        Collect();
        if (std::string error; !_recorder.Begin(*request, error))
        {
            return error;
        }
        _ours = true;
        _step.reset();
        _steps = false;
        _oneStep = true;
        // The bytes too: the next recording has the memory
        std::string().swap(_capture);
        _frames = 0;
        _endedBy.clear();
        ++_id;
        return {};
    }

    void HostProfile::Stop()
    {
        if (_ours)
        {
            _recorder.Stop();
            Collect();
        }
    }

    void HostProfile::NoteFrame(const std::optional<double> deltaSeconds)
    {
        if (!_ours || (_recorder.GetState() != ProfileState::Recording && _recorder.GetState() != ProfileState::WarmingUp))
        {
            return;
        }
        if (!_steps)
        {
            _steps = true;
            _step = deltaSeconds;
        }
        _oneStep = _oneStep && deltaSeconds.has_value() && deltaSeconds == _step;
    }

    void HostProfile::Collect()
    {
        if (!_ours || _recorder.GetState() == ProfileState::Recording || _recorder.GetState() == ProfileState::WarmingUp)
        {
            return;
        }
        _ours = false;
        const auto capture = _recorder.Take();
        if (!capture)
        {
            return; // stopped while it warmed up
        }
        Diagnostics::ProfileEnvironment environment = _describe();
        environment.fixedFrameSeconds = _steps && _oneStep ? _step.value_or(0.0) : 0.0;
        std::ostringstream stream;
        Diagnostics::WriteProfileCapture(stream, *capture, environment);
        _capture = std::move(stream).str();
        _frames = capture->frames;
        _endedBy = std::string(ToString(capture->endedBy));
    }

    nlohmann::json HostProfile::Info()
    {
        Collect();
        nlohmann::json info{{"available", Profiling::kRecorderBuilt}, {"id", _id}};
        if (_ours)
        {
            info["state"] = _recorder.GetState() == ProfileState::WarmingUp ? "warmup" : "recording";
            info["frames"] = _recorder.GetFrames();
            return info;
        }
        info["state"] = _capture.empty() ? "idle" : "ready";
        info["frames"] = _frames;
        if (!_capture.empty())
        {
            info["size"] = _capture.size();
            info["endedBy"] = _endedBy;
        }
        return info;
    }

    std::string HostProfile::Read(const std::uint32_t id, const std::uint32_t offset, const std::uint32_t maxBytes,
                                  std::vector<std::uint8_t> &data)
    {
        Collect();
        if (id != 0 && id != _id)
        {
            return "That recording is gone: a newer one took its place";
        }
        if (_capture.empty())
        {
            return _ours ? "The recording is still running" : "There is no recording";
        }
        if (offset > _capture.size())
        {
            return "offset is past the capture's end";
        }
        const std::size_t count = std::min<std::size_t>({maxBytes, MaxChunkBytes, _capture.size() - offset});
        const auto begin = _capture.begin() + static_cast<std::ptrdiff_t>(offset);
        data.assign(begin, begin + static_cast<std::ptrdiff_t>(count));
        return {};
    }
}

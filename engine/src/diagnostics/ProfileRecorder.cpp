#include "engine/diagnostics/ProfileRecorder.hpp"

#include <algorithm>
#include <utility>

namespace N2Engine::Diagnostics
{
    std::string_view ToString(const ProfileEnd end)
    {
        switch (end)
        {
        case ProfileEnd::Frames:
            return "frames";
        case ProfileEnd::Time:
            return "time";
        case ProfileEnd::SlowFrame:
            return "slowFrame";
        case ProfileEnd::BufferFull:
            return "bufferFull";
        case ProfileEnd::Asked:
            break;
        }
        return "asked";
    }

    namespace
    {
        Profiling::EventKind KindOf(const Profiling::RawEvent &event)
        {
            return static_cast<Profiling::EventKind>(event.kindAndName >> Profiling::kKindShift);
        }

        /// Leaves out what came before the frame `first` began. A scope of another thread that was open then keeps its end
        /// without a begin, which readers skip (docs/profiler.html#format).
        void CutBefore(Profiling::Recording &recording, const std::uint32_t first)
        {
            if (recording.lanes.empty())
            {
                return;
            }
            const std::vector<Profiling::RawEvent> &main = recording.lanes.front().events;
            const auto begin = std::ranges::find_if(main, [first](const Profiling::RawEvent &event)
                                                    { return KindOf(event) == Profiling::EventKind::FrameBegin &&
                                                             event.argument >= first; });
            if (begin == main.end())
            {
                return;
            }
            const std::uint64_t from = begin->time;
            for (Profiling::Lane &lane : recording.lanes)
            {
                if (lane.gpu)
                {
                    // Its frames come later than the CPU's of the same number: by number, not by time
                    lane.events.erase(lane.events.begin(),
                                      std::ranges::find_if(lane.events, [first](const Profiling::RawEvent &event)
                                                           { return KindOf(event) == Profiling::EventKind::FrameBegin &&
                                                                    event.argument >= first; }));
                    continue;
                }
                const auto kept = std::ranges::find_if(lane.events, [from](const Profiling::RawEvent &event)
                                                       {
                                                           const Profiling::EventKind kind = KindOf(event);
                                                           // These two hold no time
                                                           return kind != Profiling::EventKind::Counter &&
                                                                  kind != Profiling::EventKind::Calls && event.time >= from;
                                                       });
                lane.events.erase(lane.events.begin(), kept);
            }
        }
    }

    bool ProfileRecorder::Begin(const ProfileRequest &request, std::string &error)
    {
        if (!Profiling::kRecorderBuilt)
        {
            error = "This build has no profiler (N2ENGINE_USE_PROFILER is OFF: a release package has it only when the "
                    "project's build.profiler is true)";
            return false;
        }
        if (_state == ProfileState::WarmingUp || _state == ProfileState::Recording)
        {
            error = "A profiler recording is already running";
            return false;
        }
        if (request.level == Profiling::Level::Off || request.seconds < 0.0 || request.slowerThanMs < 0.0)
        {
            error = "A profiler recording needs a level, and limits that are not negative";
            return false;
        }
        _request = request;
        _frames = 0;
        _frameOpen = false;
        _slowFrame.reset();
        _framesAfterSlow = 0;
        _state = ProfileState::WarmingUp;
        if (request.warmupFrames == 0 && !StartNow())
        {
            _state = ProfileState::Idle;
            error = "The profiler could not get the memory for its buffers";
            return false;
        }
        return true;
    }

    bool ProfileRecorder::StartNow()
    {
        if (!Profiling::Start({.level = _request.level,
                               .mainEvents = _request.mainEvents,
                               .threadEvents = _request.threadEvents,
                               .keepNewest = _request.slowerThanMs > 0.0}))
        {
            return false;
        }
        _state = ProfileState::Recording;
        _frames = 0;
        if (_startGpu)
        {
            _startGpu();
        }
        _started = Clock::now();
        return true;
    }

    void ProfileRecorder::Stop()
    {
        if (_state == ProfileState::WarmingUp)
        {
            _state = ProfileState::Idle;
        }
        else if (_state == ProfileState::Recording)
        {
            Finish(ProfileEnd::Asked);
        }
    }

    void ProfileRecorder::Discard()
    {
        Stop();
        if (_state == ProfileState::Finished)
        {
            static_cast<void>(Profiling::Take());
            _state = ProfileState::Idle;
        }
    }

    void ProfileRecorder::Finish(const ProfileEnd end)
    {
        Profiling::Stop();
        if (_stopGpu)
        {
            _stopGpu();
        }
        _endedBy = end;
        _frameOpen = false;
        _state = ProfileState::Finished;
    }

    std::optional<ProfileCapture> ProfileRecorder::Take()
    {
        if (_state != ProfileState::Finished)
        {
            return std::nullopt;
        }
        _state = ProfileState::Idle;
        ProfileCapture capture{_request, _endedBy, _frames, _slowFrame, Profiling::Take()};
        if (_request.slowerThanMs > 0.0)
        {
            if (_slowFrame)
            {
                CutBefore(capture.recording, *_slowFrame > _request.framesBefore ? *_slowFrame - _request.framesBefore : 0);
            }
            // What is in the capture, not what went by: the ring lost the older ones
            capture.frames = 0;
            if (!capture.recording.lanes.empty())
            {
                capture.frames = static_cast<std::uint32_t>(
                    std::ranges::count(capture.recording.lanes.front().events, Profiling::EventKind::FrameEnd, KindOf));
            }
        }
        return capture;
    }

    void ProfileRecorder::BeginFrame(const std::optional<std::uint32_t> frame)
    {
        _frame = frame.value_or(_frame + 1);
        if (_state == ProfileState::WarmingUp && _frames >= _request.warmupFrames && !StartNow())
        {
            _state = ProfileState::Idle; // no memory: the host sees that nothing runs
        }
        if (_state != ProfileState::Recording)
        {
            return;
        }
        _frameOpen = true;
        if (_request.slowerThanMs > 0.0)
        {
            _frameStarted = Clock::now();
        }
        Profiling::FrameBegin(_frame);
    }

    void ProfileRecorder::EndFrame()
    {
        if (_state == ProfileState::WarmingUp)
        {
            ++_frames;
            return;
        }
        if (_state != ProfileState::Recording || !_frameOpen)
        {
            return;
        }
        Profiling::FrameEnd();
        _frameOpen = false;
        ++_frames;

        if (_slowFrame)
        {
            if (++_framesAfterSlow >= _request.framesAfter)
            {
                Finish(ProfileEnd::SlowFrame);
            }
            return;
        }
        if (_request.slowerThanMs > 0.0 &&
            std::chrono::duration<double, std::milli>(Clock::now() - _frameStarted).count() > _request.slowerThanMs)
        {
            _slowFrame = _frame;
            if (_request.framesAfter == 0)
            {
                Finish(ProfileEnd::SlowFrame);
            }
            return;
        }
        if (_request.frames != 0 && _frames >= _request.frames)
        {
            Finish(ProfileEnd::Frames);
        }
        else if (_request.seconds > 0.0 &&
                 std::chrono::duration<double>(Clock::now() - _started).count() >= _request.seconds)
        {
            Finish(ProfileEnd::Time);
        }
        else if (Profiling::DroppedHere() > 0)
        {
            Finish(ProfileEnd::BufferFull);
        }
    }
}

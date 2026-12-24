#include "engine/FramePacer.hpp"

#include <algorithm>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace N2Engine
{
#if defined(_WIN32)
    namespace
    {
        /// Null before Windows 10 version 1803, which has no such timer
        struct PreciseTimer
        {
            HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            PreciseTimer() = default;
            ~PreciseTimer()
            {
                if (handle != nullptr)
                {
                    CloseHandle(handle);
                }
            }
            PreciseTimer(const PreciseTimer &) = delete;
            PreciseTimer &operator=(const PreciseTimer &) = delete;
        };
    }
#endif

    void FramePacer::SetMaxRate(const int framesPerSecond)
    {
        const int rate = framesPerSecond <= 0 ? 0 : std::clamp(framesPerSecond, kLowestRate, kHighestRate);
        if (rate != _rate)
        {
            _rate = rate;
            _next.reset();
        }
    }

    FramePacer::Clock::duration FramePacer::Interval() const
    {
        return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / _rate));
    }

    FramePacer::Clock::duration FramePacer::Remaining(const Clock::time_point now) const
    {
        return _next ? std::max(*_next - now, Clock::duration::zero()) : Clock::duration::zero();
    }

    bool FramePacer::IsDue(const Clock::time_point now) const
    {
        return !_next || Remaining(now) <= Interval() / 8;
    }

    void FramePacer::FrameBegins(const Clock::time_point now)
    {
        if (_rate == 0)
        {
            return;
        }
        const Clock::duration interval = Interval();
        _next = _next && now <= *_next + interval ? *_next + interval : now + interval;
    }

    void FramePacer::SleepUntil(const Clock::time_point time)
    {
#if defined(_WIN32)
        thread_local const PreciseTimer timer;
        while (timer.handle != nullptr)
        {
            const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(time - Clock::now()).count();
            LARGE_INTEGER due;
            due.QuadPart = -(left / 100); // in units of 100 ns, negative: from now
            if (due.QuadPart >= 0)
            {
                return;
            }
            if (!SetWaitableTimerEx(timer.handle, &due, 0, nullptr, nullptr, nullptr, 0) ||
                WaitForSingleObject(timer.handle, INFINITE) != WAIT_OBJECT_0)
            {
                break;
            }
        }
#endif
        std::this_thread::sleep_until(time);
    }
}

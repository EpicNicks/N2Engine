#pragma once

#include <chrono>
#include <optional>

namespace N2Engine
{
    /**
     * When the next frame may begin under a maximum frame rate (docs/application.html#max-frame-rate). It keeps a schedule of
     * frame times and only says how long is left: Application::WaitForFrame sleeps that long, and a loop that the system drives
     * leaves out the frames that are not due (Application::IsFrameDue).
     */
    class FramePacer
    {
    public:
        using Clock = std::chrono::steady_clock;

        /// A frame longer than the 0.25 s that the fixed steps catch up on would slow the game down
        static constexpr int kLowestRate = 5;
        static constexpr int kHighestRate = 1000;

        /// Frames a second; 0 or less: no maximum. Others are clamped to kLowestRate and kHighestRate.
        void SetMaxRate(int framesPerSecond);
        /// 0: none
        [[nodiscard]] int GetMaxRate() const { return _rate; }

        /// How long until the next frame may begin; zero without a maximum, or when it is due
        [[nodiscard]] Clock::duration Remaining(Clock::time_point now) const;
        /// For a loop that is called once per screen refresh: due also when less than an eighth of a frame is left, since the
        /// next call would be late by more. The schedule keeps the rate from being passed over several frames.
        [[nodiscard]] bool IsDue(Clock::time_point now) const;
        /// A frame begins. The next is one interval after this one was due, so that a wait that ends late does not add up;
        /// after more than a whole interval too late it is counted from `now`.
        void FrameBegins(Clock::time_point now);

        /// Sleeps until `time` without a busy loop. On Windows by a high-resolution timer: a plain sleep there is up to a tick
        /// of the system's clock (15.6 ms) late.
        static void SleepUntil(Clock::time_point time);

    private:
        [[nodiscard]] Clock::duration Interval() const;

        int _rate = 0;
        std::optional<Clock::time_point> _next;
    };
}

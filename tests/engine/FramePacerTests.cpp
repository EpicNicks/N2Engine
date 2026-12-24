#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>

#include "engine/FramePacer.hpp"

// The maximum frame rate (issue #610; docs/application.html#max-frame-rate), on made-up times
using N2Engine::FramePacer;
using namespace std::chrono_literals;

namespace
{
    constexpr FramePacer::Clock::time_point kStart{1h};

    double Milliseconds(const FramePacer::Clock::duration time)
    {
        return std::chrono::duration<double, std::milli>(time).count();
    }

    /// Frames in `seconds` of a loop that the system calls `refreshRate` times a second
    int FramesDrawn(FramePacer &pacer, const int refreshRate, const int seconds)
    {
        int frames = 0;
        for (std::int64_t i = 0; i < std::int64_t{refreshRate} * seconds; ++i)
        {
            const auto now = kStart + std::chrono::nanoseconds(1'000'000'000 * i / refreshRate);
            if (pacer.IsDue(now))
            {
                pacer.FrameBegins(now);
                ++frames;
            }
        }
        return frames;
    }
}

TEST(FramePacerTest, WithoutAMaximumEveryFrameIsDue)
{
    FramePacer pacer;
    EXPECT_EQ(pacer.GetMaxRate(), 0);
    pacer.FrameBegins(kStart);
    EXPECT_TRUE(pacer.IsDue(kStart));
    EXPECT_EQ(pacer.Remaining(kStart).count(), 0);
}

TEST(FramePacerTest, TheRateIsClamped)
{
    FramePacer pacer;
    pacer.SetMaxRate(1);
    EXPECT_EQ(pacer.GetMaxRate(), FramePacer::kLowestRate);
    pacer.SetMaxRate(1'000'000);
    EXPECT_EQ(pacer.GetMaxRate(), FramePacer::kHighestRate);
    pacer.SetMaxRate(-60);
    EXPECT_EQ(pacer.GetMaxRate(), 0);
}

TEST(FramePacerTest, AWaitThatEndsLateDoesNotAddUp)
{
    FramePacer pacer;
    pacer.SetMaxRate(100);
    auto now = kStart;
    pacer.FrameBegins(now);
    for (int i = 0; i < 1000; ++i)
    {
        now += pacer.Remaining(now) + 1ms; // each sleep a millisecond too long
        pacer.FrameBegins(now);
    }
    EXPECT_NEAR(Milliseconds(now - kStart), 10'000.0, 2.0);
}

TEST(FramePacerTest, FramesAreNotHurriedAfterALongOne)
{
    FramePacer pacer;
    pacer.SetMaxRate(100);
    pacer.FrameBegins(kStart);
    pacer.FrameBegins(kStart + 2s);
    EXPECT_NEAR(Milliseconds(pacer.Remaining(kStart + 2s)), 10.0, 0.01);
}

TEST(FramePacerTest, ANewRateHoldsFromTheNextFrame)
{
    FramePacer pacer;
    pacer.SetMaxRate(5);
    pacer.FrameBegins(kStart);
    pacer.SetMaxRate(100);
    EXPECT_EQ(pacer.Remaining(kStart).count(), 0);
    pacer.FrameBegins(kStart);
    EXPECT_NEAR(Milliseconds(pacer.Remaining(kStart)), 10.0, 0.01);
}

TEST(FramePacerTest, ALoopOfTheSystemLeavesOutTheFramesOverTheMaximum)
{
    const auto drawn = [](const int maximum, const int refreshRate) {
        FramePacer pacer;
        pacer.SetMaxRate(maximum);
        return FramesDrawn(pacer, refreshRate, 10);
    };
    EXPECT_NEAR(drawn(30, 60), 300, 1);
    EXPECT_NEAR(drawn(60, 60), 600, 1) << "no frame is lost to rounding";
    EXPECT_NEAR(drawn(60, 144), 600, 5);
    EXPECT_NEAR(drawn(50, 60), 500, 5) << "an average: some frames last two refreshes";
    EXPECT_EQ(drawn(120, 60), 600) << "a maximum above the screen's rate changes nothing";
}

TEST(FramePacerTest, ASleepEndsAtItsTimeOrLater)
{
    const auto until = FramePacer::Clock::now() + 20ms;
    FramePacer::SleepUntil(until);
    EXPECT_GE(FramePacer::Clock::now(), until);
    FramePacer::SleepUntil(until); // already past: returns
}

#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include <profiler/Profiler.hpp>
#include <renderer/common/Renderer.hpp>

// The profiler's GPU times (docs/profiler.html#gpu), for the tests of each backend

namespace GpuTimings
{
    namespace Profiling = N2Engine::Profiling;

    /**
     * Records `frames` frames, each drawn by `draw` (from BeginFrame to EndFrame), and checks the GPU's lane: every frame is
     * there under its own number, its passes are inside it, and they follow one another. `passes`: their names in order.
     */
    inline void Check(Renderer::Common::IRenderer &renderer, const std::uint32_t frames, const std::function<void()> &draw,
                      const std::vector<std::string> &passes)
    {
        ASSERT_TRUE(Profiling::Start({.mainEvents = 4096, .threadEvents = 4096}));
        std::string whyNot;
        if (!renderer.StartGpuTimings(whyNot))
        {
            Profiling::Stop();
            static_cast<void>(Profiling::Take());
            GTEST_SKIP() << whyNot;
        }
        Profiling::GpuTimed();
        for (std::uint32_t frame = 100; frame < 100 + frames; ++frame)
        {
            Profiling::FrameBegin(frame);
            draw();
            Profiling::FrameEnd();
        }
        Profiling::Stop();
        renderer.StopGpuTimings();
        const Profiling::Recording recording = Profiling::Take();

        EXPECT_TRUE(recording.gpuTimed);
        EXPECT_EQ(recording.gpuReason, "");
        ASSERT_FALSE(recording.lanes.empty());
        const Profiling::Lane &lane = recording.lanes.back();
        ASSERT_TRUE(lane.gpu);
        std::vector<std::uint32_t> numbers;
        std::vector<std::string> names;
        std::uint64_t last = 0;
        int depth = 0;
        for (const Profiling::RawEvent &event : lane.events)
        {
            EXPECT_GE(event.time, last);
            last = event.time;
            const std::string &name = recording.names[event.kindAndName & Profiling::kNameMask].name;
            switch (static_cast<Profiling::EventKind>(event.kindAndName >> Profiling::kKindShift))
            {
            case Profiling::EventKind::FrameBegin:
                numbers.push_back(event.argument);
                names.clear();
                break;
            case Profiling::EventKind::Begin:
                EXPECT_EQ(depth, name == "GPU frame" ? 0 : 1) << name;
                ++depth;
                if (depth == 2)
                {
                    names.push_back(name);
                }
                break;
            case Profiling::EventKind::End:
                --depth;
                break;
            case Profiling::EventKind::FrameEnd:
                EXPECT_EQ(depth, 0);
                EXPECT_EQ(names, passes) << "frame " << numbers.back();
                break;
            default:
                ADD_FAILURE() << "no other event belongs in the GPU's lane";
            }
        }
        // A driver may be too far behind for a frame to be timed, but the times that are there are in order
        EXPECT_FALSE(numbers.empty());
        EXPECT_TRUE(std::ranges::is_sorted(numbers));
        EXPECT_TRUE(std::ranges::all_of(numbers, [&](const std::uint32_t n) { return n >= 100 && n < 100 + frames; }));
        EXPECT_EQ(std::ranges::adjacent_find(numbers), numbers.end());
        EXPECT_GT(lane.events.back().time, lane.events.front().time);
    }
}

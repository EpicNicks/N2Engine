#pragma once

#include <array>
#include <cstdint>
#include <string>

#include <glad/glad.h>

#include "renderer/common/GpuTimings.hpp"

namespace Renderer::OpenGL
{
    /**
     * Timestamps (glQueryCounter, OpenGL 3.3) at the bounds of the frame's passes, read some frames later when they are there.
     * With the renderer's context current.
     */
    class OpenGLGpuTimer
    {
    public:
        [[nodiscard]] bool Start(std::string &whyNot);
        /// Waits for the frames outstanding, and frees the queries
        void Stop();
        void BeginFrame(Common::GpuPass first);
        void BeginPass(Common::GpuPass pass);
        void EndFrame();

    private:
        // A driver queues up to three frames; a frame that finds no free slot is not timed, rather than waited for
        static constexpr std::size_t kSlots = 6;
        static constexpr std::size_t kQueries = N2Engine::Profiling::kMaxGpuMarks + 1; // the last is the frame's end
        struct Slot
        {
            std::array<GLuint, kQueries> queries{};
            Common::GpuFrameMarks marks;
            bool pending = false;
        };

        void ReadClocks();
        /// Hands over the finished frames, oldest first. Waiting for them: only at the end.
        void Collect(bool wait);

        std::array<Slot, kSlots> _slots;
        std::size_t _next = 0;
        bool _running = false;
        bool _frameOpen = false;
        std::uint32_t _framesUntilClocks = 0;
        std::uint64_t _cpuTicks = 0;
        std::uint64_t _gpuNs = 0;
    };
}

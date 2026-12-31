#pragma once

#include <cstdint>

#include <profiler/Profiler.hpp>

namespace Renderer::Common
{
    /// The parts of a frame the profiler tells apart on the GPU (IRenderer::BeginGpuPass)
    enum class GpuPass : std::uint8_t
    {
        /// Opaque and Transparent together, where the device cannot tell them apart
        Scene,
        Opaque,
        Transparent,
        PostProcess,
        Capture,
        UI
    };

    /// The pass's name in a recording: that of its scope on the CPU, where there is one
    [[nodiscard]] N2Engine::Profiling::NameId GpuPassName(GpuPass pass);

    /**
     * The passes of one frame while it is drawn: which timestamp begins which pass. A backend writes a timestamp when Begin
     * says so, and fills in the times once it has read them.
     */
    class GpuFrameMarks
    {
    public:
        /// A new frame: the one the profiler counts now
        void Reset();
        /// Whether `pass` begins here, so that a timestamp is needed: not when it goes on, nor when no mark is left
        [[nodiscard]] bool Begin(GpuPass pass);
        [[nodiscard]] std::uint32_t Count() const { return _frame.markCount; }
        [[nodiscard]] N2Engine::Profiling::GpuFrame &Frame() { return _frame; }

    private:
        N2Engine::Profiling::GpuFrame _frame;
        GpuPass _pass = GpuPass::Scene;
    };
}

#include "renderer/opengl/OpenGLGpuTimer.hpp"

namespace Renderer::OpenGL
{
    namespace Profiling = N2Engine::Profiling;

    namespace
    {
        // The two clocks drift apart by some microseconds a second. Reading the GPU's may wait for the driver's thread, so not
        // every frame.
        constexpr std::uint32_t kFramesBetweenClocks = 240;
    }

    bool OpenGLGpuTimer::Start(std::string &whyNot)
    {
        Stop();
        GLint bits = 0;
        if (glQueryCounter != nullptr && glGetQueryObjectui64v != nullptr && glGetInteger64v != nullptr)
        {
            glGetQueryiv(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &bits);
        }
        if (bits <= 0)
        {
            whyNot = "the OpenGL driver has no timestamps";
            return false;
        }
        for (Slot &slot : _slots)
        {
            glGenQueries(static_cast<GLsizei>(slot.queries.size()), slot.queries.data());
            slot.pending = false;
        }
        _next = 0;
        _running = true;
        ReadClocks();
        return true;
    }

    void OpenGLGpuTimer::Stop()
    {
        if (!_running)
        {
            return;
        }
        EndFrame();
        Collect(true);
        for (Slot &slot : _slots)
        {
            glDeleteQueries(static_cast<GLsizei>(slot.queries.size()), slot.queries.data());
            slot.queries = {};
        }
        _running = false;
    }

    void OpenGLGpuTimer::ReadClocks()
    {
        GLint64 gpu = 0;
        const std::uint64_t before = Profiling::ClockNow();
        glGetInteger64v(GL_TIMESTAMP, &gpu);
        const std::uint64_t after = Profiling::ClockNow();
        _cpuTicks = before + (after - before) / 2;
        _gpuNs = static_cast<std::uint64_t>(gpu);
        _framesUntilClocks = kFramesBetweenClocks;
    }

    void OpenGLGpuTimer::BeginFrame(const Common::GpuPass first)
    {
        if (!_running)
        {
            return;
        }
        Collect(false);
        if (_framesUntilClocks-- == 0)
        {
            ReadClocks();
        }
        if (_slots[_next].pending)
        {
            return;
        }
        _slots[_next].marks.Reset();
        _frameOpen = true;
        BeginPass(first);
    }

    void OpenGLGpuTimer::BeginPass(const Common::GpuPass pass)
    {
        if (!_frameOpen)
        {
            return;
        }
        Slot &slot = _slots[_next];
        if (slot.marks.Begin(pass))
        {
            glQueryCounter(slot.queries[slot.marks.Count() - 1], GL_TIMESTAMP);
        }
    }

    void OpenGLGpuTimer::EndFrame()
    {
        if (!_frameOpen)
        {
            return;
        }
        Slot &slot = _slots[_next];
        glQueryCounter(slot.queries.back(), GL_TIMESTAMP);
        slot.marks.Frame().cpuTicks = _cpuTicks;
        slot.marks.Frame().gpuNs = _gpuNs;
        slot.marks.Frame().sameMoment = true;
        slot.pending = true;
        _next = (_next + 1) % _slots.size();
        _frameOpen = false;
    }

    void OpenGLGpuTimer::Collect(const bool wait)
    {
        for (std::size_t i = 0; i < _slots.size(); ++i)
        {
            Slot &slot = _slots[(_next + i) % _slots.size()]; // the oldest first
            if (!slot.pending)
            {
                continue;
            }
            GLint done = GL_FALSE;
            glGetQueryObjectiv(slot.queries.back(), GL_QUERY_RESULT_AVAILABLE, &done);
            if (done == GL_FALSE && !wait)
            {
                return;
            }
            const auto read = [](const GLuint query)
            {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(query, GL_QUERY_RESULT, &ns);
                return static_cast<std::uint64_t>(ns);
            };
            Profiling::GpuFrame &frame = slot.marks.Frame();
            for (std::uint32_t mark = 0; mark < frame.markCount; ++mark)
            {
                frame.marks[mark].ns = read(slot.queries[mark]);
            }
            frame.endNs = read(slot.queries.back());
            Profiling::AddGpuFrame(frame);
            slot.pending = false;
        }
    }
}

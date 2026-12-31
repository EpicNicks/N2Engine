#include "renderer/common/GpuTimings.hpp"

#include <array>

namespace Renderer::Common
{
    namespace Profiling = N2Engine::Profiling;

    Profiling::NameId GpuPassName(const GpuPass pass)
    {
        using Profiling::Category;
        static constinit std::array<Profiling::ScopeName, 6> names{
            Profiling::ScopeName{Category::Render, "Scene"},
            Profiling::ScopeName{Category::Render, "Opaque pass"},
            Profiling::ScopeName{Category::Render, "Transparent pass"},
            Profiling::ScopeName{Category::Render, "Post-processing"},
            Profiling::ScopeName{Category::Render, "Capture the frame"},
            Profiling::ScopeName{Category::UI, "UI pass"}};
        return names[static_cast<std::size_t>(pass)].Id();
    }

    void GpuFrameMarks::Reset()
    {
        _frame = {};
        _frame.frame = Profiling::CurrentFrame();
    }

    bool GpuFrameMarks::Begin(const GpuPass pass)
    {
        if (_frame.markCount == _frame.marks.size() || (_frame.markCount > 0 && pass == _pass))
        {
            return false;
        }
        _pass = pass;
        _frame.marks[_frame.markCount++].name = GpuPassName(pass);
        return true;
    }
}

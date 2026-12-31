#include <gtest/gtest.h>

#include <renderer/common/PostProcess.hpp>
#include <renderer/webgpu/WebGpuRenderer.hpp>

#include "WebGpuDrawTestUtil.hpp"
#include "WebGpuTestFixture.hpp"
#include "common/GpuTimingsCheck.hpp"

using namespace WebGpuTesting;
using namespace WebGpuTesting::Draw;
using Renderer::Common::GpuPass;

TEST_F(WebGpuDrawTest, TheProfilerTimesTheGpusPasses)
{
    IMaterial* red = Colour(1.0f, 0.0f, 0.0f);
    IMesh* quad = MakeMesh(Quad(-1.0f, -1.0f, 1.0f, 1.0f, 0.0f));
    ASSERT_NE(red, nullptr);
    ASSERT_NE(quad, nullptr);
    Renderer::Common::PostProcessSettings blur;
    blur.blur = true;
    blur.blurIterations = 2;
    ASSERT_TRUE(blur.IsActive());
    GpuTimings::Check(R(), 12, [&] {
        R().BeginFrame();
        R().BeginGpuPass(GpuPass::Opaque);
        R().DrawMesh(quad, Identity, red);
        R().BeginGpuPass(GpuPass::Transparent);
        R().DrawMesh(quad, Identity, red);
        R().BeginGpuPass(GpuPass::PostProcess);
        R().ApplyPostProcess(blur);
        R().BeginGpuPass(GpuPass::UI);
        R().DrawMesh(quad, Identity, red);
        R().EndFrame();
    }, {"Scene", "Post-processing", "UI pass"});
    // Off again: marks cost nothing and change nothing
    (void)RenderFrame([&] {
        R().BeginGpuPass(GpuPass::UI);
        R().DrawMesh(quad, Identity, red);
    });
}

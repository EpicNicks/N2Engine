#include <gtest/gtest.h>

#include "WebGpuDrawTestUtil.hpp"
#include "WebGpuTestFixture.hpp"
#include "common/InstancedDrawScenes.hpp"

// IRenderer::DrawMeshInstanced in the WebGPU backend: one DrawIndexed for all the copies, with the instances in the frame's
// ring. On a Dawn adapter (skipped where there is none).

using WebGpuTesting::Draw::WebGpuDrawTest; // the macro makes a class name of it, so it takes no '::'

TEST_F(WebGpuDrawTest, TheCopiesOfOneInstancedDrawAreTheSameAsSingleDraws)
{
    InstancedDrawTesting::ExpectInstancedDraws(R(), true);
}

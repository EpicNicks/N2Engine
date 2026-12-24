#include <gtest/gtest.h>

#include <renderer/software/SoftwareRenderer.hpp>

#include "common/InstancedDrawScenes.hpp"

// IRenderer::DrawMeshInstanced in the software renderer, which draws the copies one after another

TEST(SoftwareInstancedDrawTest, TheCopiesOfOneDrawAreTheSameAsSingleDraws)
{
    Renderer::Software::SoftwareRenderer renderer;
    ASSERT_TRUE(renderer.Initialize(nullptr, InstancedDrawTesting::Size, InstancedDrawTesting::Size));
    renderer.Clear(0.0f, 0.0f, 0.0f, 1.0f);
    InstancedDrawTesting::ExpectInstancedDraws(renderer, false);
    renderer.Shutdown();
}

#include <gtest/gtest.h>

#include "VulkanDrawTestUtil.hpp"
#include "VulkanTestFixture.hpp"
#include "common/InstancedDrawScenes.hpp"

// IRenderer::DrawMeshInstanced in the Vulkan backend: one vkCmdDrawIndexed for all the copies, with the instances in the
// frame's ring. On a Vulkan device (lavapipe in CI), validation on.

using VulkanTesting::Draw::VulkanDrawTest; // the macro makes a class name of it, so it takes no '::'

TEST_F(VulkanDrawTest, TheCopiesOfOneInstancedDrawAreTheSameAsSingleDraws)
{
    InstancedDrawTesting::ExpectInstancedDraws(R(), true);
}

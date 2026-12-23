#include <gtest/gtest.h>

#include "VulkanDrawTestUtil.hpp"
#include "VulkanTestFixture.hpp"
#include "common/InstancedDrawScenes.hpp"

// IRenderer::DrawMeshInstanced in the Vulkan backend: one vkCmdDrawIndexed for all the copies, with the instances in the
// frame's ring. On a Vulkan device (lavapipe in CI), validation on.

TEST_F(VulkanTesting::Draw::VulkanDrawTest, TheCopiesOfOneInstancedDrawAreTheSameAsSingleDraws)
{
    InstancedDrawTesting::ExpectInstancedDraws(R(), true);
}

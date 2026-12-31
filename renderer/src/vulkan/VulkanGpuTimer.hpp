#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "renderer/common/GpuTimings.hpp"

namespace Renderer::Vulkan
{
    /**
     * Timestamps in each frame's commands, read when the frame's slot comes round again: its fence has been waited for by
     * then, so nothing waits for them. One query pool per frame in flight. With the renderer's mutex held.
     */
    class VulkanGpuTimer
    {
    public:
        /// The device's facts, which decide what can be timed
        struct Device
        {
            VkPhysicalDevice physical = VK_NULL_HANDLE;
            VkDevice device = VK_NULL_HANDLE;
            std::uint32_t queueFamily = 0;
            std::uint32_t frames = 0; // in flight
        };

        [[nodiscard]] bool Start(const Device &device, std::string &whyNot);
        /// With the device idle, or gone: nothing is read
        void Destroy();
        [[nodiscard]] bool Running() const { return !_slots.empty(); }

        /// The slot's last frame has finished: hands over its times
        void Collect(std::uint32_t slot);
        /// Outside a render pass
        void BeginFrame(std::uint32_t slot, VkCommandBuffer commands);
        void BeginPass(Common::GpuPass pass, VkCommandBuffer commands);
        /// Outside a render pass
        void EndFrame(VkCommandBuffer commands);
        /// Right before the frame is submitted
        void Submitted();
        void AbandonFrame() { _open = nullptr; }

    private:
        struct Slot
        {
            VkQueryPool pool = VK_NULL_HANDLE;
            Common::GpuFrameMarks marks;
            bool pending = false;
        };

        VkDevice _device = VK_NULL_HANDLE;
        std::vector<Slot> _slots;
        Slot *_open = nullptr;
        double _nsPerTick = 1.0;
        std::uint64_t _validBits = ~std::uint64_t{0};
        bool _passes = true; // whether the passes can be told apart
    };
}

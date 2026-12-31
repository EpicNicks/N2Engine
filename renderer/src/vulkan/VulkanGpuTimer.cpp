#include "VulkanGpuTimer.hpp"

#include <algorithm>
#include <array>

namespace Renderer::Vulkan
{
    namespace Profiling = N2Engine::Profiling;

    namespace
    {
        constexpr std::uint32_t kQueries = Profiling::kMaxGpuMarks + 1; // the last is the frame's end

        /// A GPU that draws tile by tile does the work of a whole render pass at once: timestamps inside one say nothing
        bool DrawsInTiles(const std::uint32_t vendor)
        {
            constexpr std::array<std::uint32_t, 5> vendors{0x13B5 /* Arm */, 0x5143 /* Qualcomm */, 0x1010 /* Imagination */,
                                                           0x106B /* Apple */, 0x14E4 /* Broadcom */};
            return std::ranges::find(vendors, vendor) != vendors.end();
        }
    }

    bool VulkanGpuTimer::Start(const Device &device, std::string &whyNot)
    {
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device.physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(device.physical, &count, families.data());
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device.physical, &properties);
        const std::uint32_t bits = device.queueFamily < count ? families[device.queueFamily].timestampValidBits : 0;
        if (bits == 0 || properties.limits.timestampPeriod <= 0.0f)
        {
            whyNot = "the Vulkan device has no timestamps";
            return false;
        }
        _device = device.device;
        _nsPerTick = static_cast<double>(properties.limits.timestampPeriod);
        _validBits = bits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1;
        _passes = !DrawsInTiles(properties.vendorID);
        _slots.resize(device.frames);
        for (Slot &slot : _slots)
        {
            VkQueryPoolCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = kQueries;
            if (vkCreateQueryPool(_device, &info, nullptr, &slot.pool) != VK_SUCCESS)
            {
                slot.pool = VK_NULL_HANDLE;
                Destroy();
                whyNot = "the Vulkan device made no query pool";
                return false;
            }
        }
        return true;
    }

    void VulkanGpuTimer::Destroy()
    {
        for (const Slot &slot : _slots)
        {
            if (slot.pool != VK_NULL_HANDLE)
            {
                vkDestroyQueryPool(_device, slot.pool, nullptr);
            }
        }
        _slots.clear();
        _open = nullptr;
    }

    void VulkanGpuTimer::Collect(const std::uint32_t index)
    {
        if (index >= _slots.size() || !_slots[index].pending)
        {
            return;
        }
        Slot &slot = _slots[index];
        slot.pending = false;
        Profiling::GpuFrame &frame = slot.marks.Frame();
        std::array<std::uint64_t, kQueries> ticks{};
        const auto read = [&](const std::uint32_t first, const std::uint32_t count)
        {
            return vkGetQueryPoolResults(_device, slot.pool, first, count, count * sizeof(std::uint64_t), &ticks[first],
                                         sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
        };
        if (!read(0, frame.markCount) || !read(kQueries - 1, 1))
        {
            return;
        }
        const auto toNs = [this](const std::uint64_t value)
        { return static_cast<std::uint64_t>(static_cast<double>(value & _validBits) * _nsPerTick); };
        for (std::uint32_t mark = 0; mark < frame.markCount; ++mark)
        {
            frame.marks[mark].ns = toNs(ticks[mark]);
        }
        frame.endNs = toNs(ticks[kQueries - 1]);
        frame.gpuNs = frame.marks[0].ns;
        Profiling::AddGpuFrame(frame);
    }

    void VulkanGpuTimer::BeginFrame(const std::uint32_t slot, const VkCommandBuffer commands)
    {
        if (slot >= _slots.size())
        {
            return;
        }
        _open = &_slots[slot];
        _open->marks.Reset();
        vkCmdResetQueryPool(commands, _open->pool, 0, kQueries);
        if (_open->marks.Begin(_passes ? Common::GpuPass::Opaque : Common::GpuPass::Scene))
        {
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, _open->pool, 0);
        }
    }

    void VulkanGpuTimer::BeginPass(const Common::GpuPass pass, const VkCommandBuffer commands)
    {
        if (_open != nullptr && _passes && _open->marks.Begin(pass))
        {
            // When everything before it is done
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, _open->pool, _open->marks.Count() - 1);
        }
    }

    void VulkanGpuTimer::EndFrame(const VkCommandBuffer commands)
    {
        if (_open != nullptr)
        {
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, _open->pool, kQueries - 1);
        }
    }

    void VulkanGpuTimer::Submitted()
    {
        if (_open != nullptr)
        {
            _open->marks.Frame().cpuTicks = Profiling::ClockNow();
            _open->pending = true;
            _open = nullptr;
        }
    }
}

#include "WebGpuInternal.hpp"

#include <algorithm>

// The profiler's GPU times (docs/profiler.html#gpu): core WebGPU writes timestamps only where a render pass begins and ends, so
// the parts of a frame are its render passes, and the UI gets one of its own while they are timed. The values are resolved into
// a buffer at the frame's end and read once its map completes, some frames later.

namespace Renderer::WebGpu
{
    namespace Profiling = N2Engine::Profiling;

    namespace
    {
        void OnTimesMapped(WGPUMapAsyncStatus status, WGPUStringView, void* userdata1, void*)
        {
            const std::unique_ptr<std::shared_ptr<MapResult>> holder(static_cast<std::shared_ptr<MapResult>*>(userdata1));
            (*holder)->status = status;
            (*holder)->done = true;
        }

        BufferRef MakeTimesBuffer(const WGPUDevice device, const WGPUBufferUsage usage)
        {
            WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
            descriptor.label = ToView("N2Engine GPU times");
            descriptor.usage = usage;
            descriptor.size = GpuTimer::kQueries * sizeof(std::uint64_t);
            return BufferRef(wgpuDeviceCreateBuffer(device, &descriptor));
        }
    }

    bool GpuTimer::Start(const WGPUDevice device, std::string& whyNot)
    {
        Destroy();
        if (!wgpuDeviceHasFeature(device, WGPUFeatureName_TimestampQuery))
        {
            whyNot = "the WebGPU device has no timestamps";
            return false;
        }
        for (Slot& slot : slots)
        {
            WGPUQuerySetDescriptor descriptor = WGPU_QUERY_SET_DESCRIPTOR_INIT;
            descriptor.label = ToView("N2Engine GPU times");
            descriptor.type = WGPUQueryType_Timestamp;
            descriptor.count = kQueries;
            slot.queries.Reset(wgpuDeviceCreateQuerySet(device, &descriptor));
            slot.resolved = MakeTimesBuffer(device, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
            slot.readable = MakeTimesBuffer(device, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
            if (!slot.queries || !slot.resolved || !slot.readable)
            {
                Destroy();
                whyNot = "the WebGPU device made no queries";
                return false;
            }
        }
        running = true;
        return true;
    }

    void GpuTimer::Destroy()
    {
        slots = {};
        next = 0;
        open = nullptr;
        running = false;
    }

    void GpuTimer::BeginFrame()
    {
        if (!running)
        {
            return;
        }
        Collect();
        pass = Common::GpuPass::Scene;
        // Every slot still waits for its times: this frame goes without
        open = slots[next].map ? nullptr : &slots[next];
        if (open != nullptr)
        {
            open->marks.Reset();
            open->used = 0;
        }
    }

    const WGPUPassTimestampWrites* GpuTimer::ForPass()
    {
        if (open == nullptr)
        {
            return nullptr;
        }
        if (open->used + 2 > kQueries)
        {
            open = nullptr; // more passes than there is room for: no times rather than a part of them
            return nullptr;
        }
        if (open->marks.Begin(pass))
        {
            open->begins[open->marks.Count() - 1] = open->used;
        }
        writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = open->queries.Get();
        writes.beginningOfPassWriteIndex = open->used;
        writes.endOfPassWriteIndex = open->used + 1;
        open->used += 2;
        return &writes;
    }

    void GpuTimer::Resolve(const WGPUCommandEncoder encoder)
    {
        if (open == nullptr || open->used == 0)
        {
            open = nullptr;
            return;
        }
        wgpuCommandEncoderResolveQuerySet(encoder, open->queries.Get(), 0, open->used, open->resolved.Get(), 0);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, open->resolved.Get(), 0, open->readable.Get(), 0,
                                             open->used * sizeof(std::uint64_t));
        open->marks.Frame().cpuTicks = Profiling::ClockNow();
    }

    void GpuTimer::Submitted()
    {
        if (open == nullptr)
        {
            return;
        }
        open->map = std::make_shared<MapResult>();
        WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
#ifdef __EMSCRIPTEN__
        callback.mode = WGPUCallbackMode_AllowSpontaneous;
#else
        callback.mode = WGPUCallbackMode_AllowProcessEvents;
#endif
        callback.callback = OnTimesMapped;
        callback.userdata1 = new std::shared_ptr<MapResult>(open->map);
        wgpuBufferMapAsync(open->readable.Get(), WGPUMapMode_Read, 0, open->used * sizeof(std::uint64_t), callback);
        open = nullptr;
        next = (next + 1) % slots.size();
    }

    void GpuTimer::Collect()
    {
        for (std::size_t i = 0; i < slots.size(); ++i)
        {
            Slot& slot = slots[(next + i) % slots.size()]; // the oldest first
            if (!slot.map)
            {
                continue;
            }
            if (!slot.map->done)
            {
                return;
            }
            const bool mapped = slot.map->status == WGPUMapAsyncStatus_Success;
            slot.map.reset();
            if (!mapped)
            {
                continue;
            }
            const std::size_t size = slot.used * sizeof(std::uint64_t);
            if (const void* const range = wgpuBufferGetConstMappedRange(slot.readable.Get(), 0, size))
            {
                std::array<std::uint64_t, kQueries> times{};
                std::memcpy(times.data(), range, size);
                Profiling::GpuFrame& frame = slot.marks.Frame();
                for (std::uint32_t mark = 0; mark < frame.markCount; ++mark)
                {
                    frame.marks[mark].ns = times[slot.begins[mark]];
                }
                frame.endNs = *std::max_element(times.begin(), times.begin() + slot.used);
                frame.gpuNs = frame.marks[0].ns;
                Profiling::AddGpuFrame(frame);
            }
            wgpuBufferUnmap(slot.readable.Get());
        }
    }

    bool WebGpuRenderer::StartGpuTimings(std::string& whyNot)
    {
        std::lock_guard lock(_mutex);
        if (!_initialized || _state->lost.load() || _frameOpen)
        {
            whyNot = "the WebGPU renderer is not ready";
            return false;
        }
        return _state->gpuTimer.Start(_state->device.Get(), whyNot);
    }

    void WebGpuRenderer::StopGpuTimings()
    {
        std::lock_guard lock(_mutex);
        if (!_state->gpuTimer.running)
        {
            return;
        }
        AbandonOpenFrame();
        FlushLocked(); // natively waits until the queue is done and delivers the maps; a browser gives what has arrived
        _state->gpuTimer.Collect();
        _state->gpuTimer.Destroy();
    }

    void WebGpuRenderer::BeginGpuPass(const Common::GpuPass pass)
    {
        std::lock_guard lock(_mutex);
        GpuTimer& timer = _state->gpuTimer;
        // The opaque and transparent draws share a render pass
        if (!_frameOpen || timer.open == nullptr || pass == Common::GpuPass::Opaque || pass == Common::GpuPass::Transparent)
        {
            return;
        }
        timer.pass = pass;
        // Post-processing and captures end the frame's render pass themselves
        if (pass == Common::GpuPass::UI)
        {
            EndPass();
            if (!BeginPass(true))
            {
                LogOnce("could not begin a render pass; the rest of the frame is skipped");
            }
        }
    }
}

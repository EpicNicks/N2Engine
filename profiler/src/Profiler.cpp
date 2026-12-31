#include "profiler/Profiler.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <tuple>

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__EMSCRIPTEN__)
#define N2_PROFILER_TSC 1
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <cpuid.h>
#include <x86intrin.h>
#endif
#else
#define N2_PROFILER_TSC 0
#endif

namespace N2Engine::Profiling
{
    namespace Detail
    {
        constinit std::atomic<std::uint8_t> level{0};
        constinit std::atomic<std::uint32_t> session{0};
        constinit thread_local ThreadState thread;
    }

    namespace
    {
        using SteadyClock = std::chrono::steady_clock;

        // Of a ring that wrapped around, the oldest events are left out: a scope that was open when the recording stopped
        // may still write its end over them. No thread has this many scopes open.
        constexpr std::size_t kRingMargin = 256;
        constexpr std::size_t kLeastEvents = 8192; // the calibration needs them

        /// A thread that records, or may. The thread alone touches its buffer (`current`) while it runs; the next one
        /// (`pending`) is made by Start and taken by the thread itself, so no buffer is freed under a thread's feet.
        struct Slot
        {
            std::string name;
            Detail::ThreadState *state = nullptr; // null once the thread has ended
            std::unique_ptr<RawEvent[]> current;
            std::unique_ptr<RawEvent[]> pending;
            std::uint32_t session = 0; // the recording `current` belongs to
            // What an ended thread left
            std::size_t written = 0;
            std::uint64_t dropped = 0;
            std::uint64_t firstDropTime = 0;
        };

        struct Registry
        {
            std::mutex mutex;
            std::vector<std::shared_ptr<Slot>> slots;
            std::uint32_t threadsNamed = 0;

            std::vector<NameInfo> names{NameInfo{}};
            std::map<std::tuple<Category, std::string, std::string>, NameId, std::less<>> nameIds;
            std::vector<ObjectInfo> objects{ObjectInfo{}};
            std::map<std::string, ObjectId, std::less<>> objectIds;

            StartOptions options;
            bool running = false;
            bool taken = true;
            std::shared_ptr<Slot> main;
            std::uint64_t startTime = 0;
            std::uint64_t stopTime = 0;
            SteadyClock::time_point startSteady{};
            double ticksPerSecond = 1.0;
            double clockStepNs = 0.0;
            double scopeNs = 0.0;
            double scopeInsideNs = 0.0;

            bool gpuTimed = false;
            std::string gpuReason;
            std::vector<GpuFrame> gpuFrames; // a ring of kMaxGpuFrames with keepNewest
            std::size_t gpuFramesSeen = 0;
        };
        std::atomic<std::uint32_t> currentFrame{0};

        // Never destroyed: a thread may end after the statics have
        Registry &TheRegistry()
        {
            static Registry *const registry = new Registry;
            return *registry;
        }

        /// The thread's slot; says goodbye when the thread ends
        struct SlotOwner
        {
            std::shared_ptr<Slot> slot;
            ~SlotOwner()
            {
                if (!slot)
                {
                    return;
                }
                Registry &registry = TheRegistry();
                const std::scoped_lock lock(registry.mutex);
                const Detail::ThreadState &state = Detail::thread;
                slot->written = state.written.load(std::memory_order_relaxed);
                slot->dropped = state.dropped.load(std::memory_order_relaxed);
                slot->firstDropTime = state.firstDropTime;
                slot->state = nullptr;
                slot->pending.reset();
                if (registry.taken || slot->session != Detail::session.load(std::memory_order_relaxed))
                {
                    std::erase(registry.slots, slot);
                }
                Detail::thread.session = 0;
                Detail::thread.events = nullptr;
            }
        };
        thread_local SlotOwner slotOwner;

        // ---- the clock ----

        bool tscInUse = false; // written by Start before anything records

        bool HasSteadyTsc()
        {
#if N2_PROFILER_TSC
            // "Invariant TSC": counts at one rate on every core, whatever the power state
#ifdef _MSC_VER
            std::array<int, 4> registers{};
            __cpuid(registers.data(), static_cast<int>(0x80000000u));
            if (static_cast<unsigned>(registers[0]) < 0x80000007u)
            {
                return false;
            }
            __cpuid(registers.data(), static_cast<int>(0x80000007u));
            return (registers[3] & (1 << 8)) != 0;
#else
            unsigned a = 0, b = 0, c = 0, d = 0;
            return __get_cpuid(0x80000007u, &a, &b, &c, &d) != 0 && (d & (1u << 8)) != 0;
#endif
#else
            return false;
#endif
        }

        [[nodiscard]] std::uint64_t Now()
        {
#if N2_PROFILER_TSC
            if (tscInUse)
            {
                return __rdtsc();
            }
#endif
            return static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(SteadyClock::now().time_since_epoch()).count());
        }

        double ClockStep()
        {
            // A browser's clock may stand still for 100 microseconds: wait for it to move, but not for long
            const auto giveUp = SteadyClock::now() + std::chrono::milliseconds(5);
            std::uint64_t least = std::numeric_limits<std::uint64_t>::max();
            std::uint64_t last = Now();
            for (int i = 0; i < 2000 || least == std::numeric_limits<std::uint64_t>::max(); ++i)
            {
                const std::uint64_t now = Now();
                if (now > last)
                {
                    least = std::min(least, now - last);
                }
                last = now;
                if (SteadyClock::now() > giveUp)
                {
                    break;
                }
            }
            return least == std::numeric_limits<std::uint64_t>::max() ? 0.0 : static_cast<double>(least);
        }

        /// Ticks a second, from the time between two readings of both clocks; waits until they are far enough apart
        double MeasureRate(const std::uint64_t sinceTicks, const SteadyClock::time_point since)
        {
            if (!tscInUse)
            {
                return 1e9;
            }
            SteadyClock::time_point now = SteadyClock::now();
            while (now - since < std::chrono::milliseconds(20))
            {
                now = SteadyClock::now();
            }
            const std::uint64_t ticks = Now();
            return static_cast<double>(ticks - sinceTicks) / std::chrono::duration<double>(now - since).count();
        }

        // ---- buffers ----

        std::unique_ptr<RawEvent[]> MakeBuffer(const std::size_t events)
        {
            // Value-initialised: every page is written to here, not at the first event that lands on it
            return std::unique_ptr<RawEvent[]>(new (std::nothrow) RawEvent[events]());
        }

        std::size_t Capacity(const StartOptions &options, const bool main)
        {
            const std::size_t wanted = std::max(main ? options.mainEvents : options.threadEvents, kLeastEvents);
            return options.keepNewest ? std::bit_ceil(wanted) : wanted;
        }

        /// The calling thread's slot, made if need be. With the lock held.
        Slot &OwnSlot(Registry &registry, const std::string_view name = {})
        {
            if (!slotOwner.slot)
            {
                slotOwner.slot = std::make_shared<Slot>();
                slotOwner.slot->state = &Detail::thread;
                registry.slots.push_back(slotOwner.slot);
                if (name.empty())
                {
                    slotOwner.slot->name = "Thread " + std::to_string(++registry.threadsNamed);
                }
            }
            if (!name.empty())
            {
                slotOwner.slot->name = name;
            }
            return *slotOwner.slot;
        }

        /// The calling thread takes its buffer of the recording in progress. With the lock held.
        bool Join(Registry &registry, Slot &slot)
        {
            Detail::ThreadState &state = Detail::thread;
            const std::uint32_t session = Detail::session.load(std::memory_order_relaxed);
            const std::size_t capacity = Capacity(registry.options, registry.main.get() == &slot);
            if (slot.pending)
            {
                slot.current = std::move(slot.pending);
            }
            else
            {
                slot.current = MakeBuffer(capacity); // a thread that began after the recording did
            }
            state.events = slot.current.get();
            state.mask = registry.options.keepNewest ? capacity - 1 : std::numeric_limits<std::size_t>::max();
            // Without memory the thread has a buffer of nothing: everything it records is dropped, and counted
            state.capacity = state.events == nullptr      ? 0
                             : registry.options.keepNewest ? std::numeric_limits<std::size_t>::max()
                                                           : capacity;
            state.written.store(0, std::memory_order_relaxed);
            state.dropped.store(0, std::memory_order_relaxed);
            state.firstDropTime = 0;
            state.session = session;
            slot.session = session;
            return state.events != nullptr;
        }

        void JoinSession()
        {
            Registry &registry = TheRegistry();
            const std::scoped_lock lock(registry.mutex);
            Join(registry, OwnSlot(registry));
        }

        /// The calling thread is in the recording after this
        void EnsureJoined()
        {
            if (Detail::thread.session != Detail::session.load(std::memory_order_acquire)) [[unlikely]]
            {
                JoinSession();
            }
        }

        void Write(const EventKind kind, const NameId name, const std::uint32_t argument, const std::uint64_t time)
        {
            Detail::ThreadState &state = Detail::thread;
            const std::size_t at = state.written.load(std::memory_order_relaxed);
            if (at >= state.capacity) [[unlikely]]
            {
                if (state.dropped.load(std::memory_order_relaxed) == 0)
                {
                    state.firstDropTime = kind == EventKind::Counter || time == 0 ? Now() : time;
                }
                state.dropped.store(state.dropped.load(std::memory_order_relaxed) + 1, std::memory_order_release);
                return;
            }
            state.events[at & state.mask] =
                RawEvent{time, (static_cast<std::uint32_t>(kind) << kKindShift) | (name & kNameMask), argument};
            state.written.store(at + 1, std::memory_order_release);
        }

        /// The begin of a scope, once it is known that it is recorded
        OpenScope Open(const NameId name, const ObjectId object)
        {
            const OpenScope scope{Detail::thread.session, name, Detail::thread.luaBytes};
            Write(EventKind::Begin, name, object, Now()); // the clock last: the rest is not the scope's time
            return scope;
        }

        /// What a scope costs, measured in the buffer about to be used (which it leaves empty)
        void Calibrate(Registry &registry, const NameId name)
        {
            constexpr std::size_t kScopes = kLeastEvents / 2 / 2;
            std::array<double, 9> whole{};
            std::array<double, 9> inside{};
            Detail::ThreadState &state = Detail::thread;
            for (std::size_t batch = 0; batch < whole.size(); ++batch)
            {
                state.written.store(0, std::memory_order_relaxed);
                const std::uint64_t begin = Now();
                for (std::size_t i = 0; i < kScopes; ++i)
                {
                    EndScope(Open(name, 0));
                }
                whole[batch] = static_cast<double>(Now() - begin) / static_cast<double>(kScopes);
                std::uint64_t within = 0;
                for (std::size_t i = 0; i < kScopes; ++i)
                {
                    within += state.events[2 * i + 1].time - state.events[2 * i].time;
                }
                inside[batch] = static_cast<double>(within) / static_cast<double>(kScopes);
            }
            state.written.store(0, std::memory_order_relaxed);
            // The median: one batch may have been interrupted
            std::ranges::nth_element(whole, whole.begin() + whole.size() / 2);
            std::ranges::nth_element(inside, inside.begin() + inside.size() / 2);
            registry.scopeNs = whole[whole.size() / 2];
            registry.scopeInsideNs = inside[inside.size() / 2];
        }

        /**
         * The GPU's lane, on the CPU's clock. Where the two clocks were read together that says how they lie to each other.
         * Else the GPU cannot have begun before it was given the work: of the frames around, the one it began soonest tells
         * how far apart the clocks are, and that is taken as the distance (right when the GPU was idle for one of them).
         */
        Lane GpuLane(const Registry &registry, const NameId whole)
        {
            constexpr std::size_t kAround = 32;
            Lane lane;
            lane.name = "GPU";
            lane.gpu = true;
            const std::size_t count = registry.gpuFrames.size();
            const std::size_t lost = registry.gpuFramesSeen - count;
            lane.overwritten = registry.options.keepNewest && lost > 0;
            lane.dropped = lane.overwritten ? 0 : lost;
            if (count == 0)
            {
                return lane;
            }
            const std::size_t first = lane.overwritten ? registry.gpuFramesSeen % kMaxGpuFrames : 0;
            const auto at = [&](const std::size_t i) -> const GpuFrame & { return registry.gpuFrames[(first + i) % count]; };
            const std::uint64_t origin = at(0).gpuNs;
            const double ticksPerNs = registry.ticksPerSecond / 1e9;
            const auto toTicks = [&](const std::uint64_t ns)
            { return static_cast<double>(static_cast<std::int64_t>(ns - origin)) * ticksPerNs; };
            const auto distance = [&](const GpuFrame &frame)
            {
                return static_cast<double>(static_cast<std::int64_t>(frame.cpuTicks - registry.startTime)) -
                       toTicks(frame.gpuNs);
            };
            const auto event = [&lane](const EventKind kind, const NameId name, const std::uint32_t argument,
                                       const std::uint64_t time)
            { lane.events.push_back({time, (static_cast<std::uint32_t>(kind) << kKindShift) | (name & kNameMask), argument}); };

            std::uint64_t busyUntilNs = 0;
            double busyUntil = 0.0; // in ticks since the recording began
            for (std::size_t i = 0; i < count; ++i)
            {
                const GpuFrame &frame = at(i);
                double offset = distance(frame);
                if (!frame.sameMoment)
                {
                    for (std::size_t j = i - std::min(i, kAround); j < std::min(count, i + kAround + 1); ++j)
                    {
                        offset = std::max(offset, distance(at(j)));
                    }
                }
                // A frame's first work may begin while the GPU still finishes the frame before: that time is counted once
                std::uint64_t beganNs = std::max(frame.marks[0].ns, busyUntilNs);
                if (frame.markCount == 0 || frame.endNs < beganNs)
                {
                    continue;
                }
                const double shift = std::max(0.0, busyUntil - (toTicks(beganNs) + offset));
                const auto time = [&](const std::uint64_t ns)
                { return registry.startTime + static_cast<std::uint64_t>(std::max(0.0, toTicks(ns) + offset + shift)); };
                event(EventKind::FrameBegin, 0, frame.frame, time(beganNs));
                event(EventKind::Begin, whole, 0, time(beganNs));
                for (std::uint32_t mark = 0; mark < frame.markCount; ++mark)
                {
                    const std::uint64_t next = mark + 1 < frame.markCount ? frame.marks[mark + 1].ns : frame.endNs;
                    const std::uint64_t endNs = std::clamp(next, beganNs, frame.endNs);
                    event(EventKind::Begin, frame.marks[mark].name, 0, time(beganNs));
                    event(EventKind::End, frame.marks[mark].name, 0, time(endNs));
                    beganNs = endNs;
                }
                event(EventKind::End, whole, 0, time(frame.endNs));
                event(EventKind::FrameEnd, 0, 0, time(frame.endNs));
                busyUntilNs = frame.endNs;
                busyUntil = toTicks(frame.endNs) + offset + shift;
            }
            if (lane.dropped > 0 && !lane.events.empty())
            {
                lane.firstDropTime = lane.events.back().time;
            }
            return lane;
        }

        std::string_view Cut(const std::string_view text)
        {
            if (text.size() <= kMaxNameBytes)
            {
                return text;
            }
            std::size_t end = kMaxNameBytes;
            while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
            {
                --end; // not in the middle of a character
            }
            return text.substr(0, end);
        }
    }

    NameId RegisterName(const Category category, const std::string_view name, const std::string_view source)
    {
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        const std::string_view kept = Cut(name);
        const auto key = std::tuple<Category, std::string, std::string>(category, kept, source);
        if (const auto known = registry.nameIds.find(key); known != registry.nameIds.end())
        {
            return known->second;
        }
        if (registry.names.size() + 1 >= kMaxNames)
        {
            // The last id: every name past the limit
            if (registry.names.size() < kMaxNames)
            {
                registry.names.push_back({Category::User, "(too many names)", {}});
            }
            return static_cast<NameId>(kMaxNames - 1);
        }
        const auto id = static_cast<NameId>(registry.names.size());
        registry.names.push_back({category, std::string(kept), std::string(source)});
        registry.nameIds.emplace(key, id);
        return id;
    }

    ObjectId RegisterObject(const std::string_view id, const std::string_view name)
    {
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        if (const auto known = registry.objectIds.find(id); known != registry.objectIds.end())
        {
            return known->second;
        }
        if (registry.objects.size() >= kMaxObjects)
        {
            return 0;
        }
        const auto object = static_cast<ObjectId>(registry.objects.size());
        registry.objects.push_back({std::string(id), std::string(Cut(name))});
        registry.objectIds.emplace(std::string(id), object);
        return object;
    }

    NameId ScopeName::Register()
    {
        const NameId id = RegisterName(_category, _name);
        _id.store(id, std::memory_order_relaxed);
        return id;
    }

    void NameThread(const std::string_view name)
    {
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        OwnSlot(registry, name);
    }

    bool Start(const StartOptions &options)
    {
        const NameId calibration = RegisterName(Category::Host, "Profiler calibration");
        Registry &registry = TheRegistry();
        {
            const std::scoped_lock lock(registry.mutex);
            if (registry.running || options.level == Level::Off)
            {
                return false;
            }
            // Threads that ended during the last recording, which is over
            std::erase_if(registry.slots, [](const auto &slot) { return slot->state == nullptr; });
            Slot &own = OwnSlot(registry, "Main");
            registry.main = slotOwner.slot;
            registry.options = options;
            registry.objects.resize(1);
            registry.objectIds.clear();
            registry.gpuTimed = false;
            registry.gpuReason.clear();
            registry.gpuFrames.clear();
            registry.gpuFramesSeen = 0;
            tscInUse = HasSteadyTsc();
            for (const auto &slot : registry.slots)
            {
                slot->pending = MakeBuffer(Capacity(options, slot.get() == &own));
                if (!slot->pending)
                {
                    for (const auto &made : registry.slots)
                    {
                        made->pending.reset();
                    }
                    return false;
                }
            }
            Detail::session.store(Detail::session.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            Join(registry, own);
            registry.running = true;
            registry.taken = false;
        }
        registry.startSteady = SteadyClock::now();
        registry.startTime = Now();
        registry.clockStepNs = ClockStep(); // in ticks until Stop knows the rate
        Calibrate(registry, calibration);
        Detail::level.store(static_cast<std::uint8_t>(options.level), std::memory_order_release);
        return true;
    }

    bool Stop()
    {
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        if (!registry.running)
        {
            return false;
        }
        Detail::level.store(0, std::memory_order_release);
        registry.stopTime = Now();
        registry.ticksPerSecond = MeasureRate(registry.startTime, registry.startSteady);
        const double nsPerTick = 1e9 / registry.ticksPerSecond;
        registry.clockStepNs *= nsPerTick;
        registry.scopeNs *= nsPerTick;
        registry.scopeInsideNs *= nsPerTick;
        registry.running = false;
        return true;
    }

    Recording Take()
    {
        const NameId gpuFrame = RegisterName(Category::Render, "GPU frame");
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        Recording recording;
        if (registry.running || registry.taken)
        {
            return recording;
        }
        registry.taken = true;
        recording.level = registry.options.level;
        recording.startTime = registry.startTime;
        recording.stopTime = registry.stopTime;
        recording.ticksPerSecond = registry.ticksPerSecond;
        recording.clockStepNs = registry.clockStepNs;
        recording.scopeNs = registry.scopeNs;
        recording.scopeInsideNs = registry.scopeInsideNs;
        recording.clock = tscInUse ? "tsc" : "steady_clock";
        recording.names = registry.names;
        recording.objects = registry.objects;

        const std::uint32_t session = Detail::session.load(std::memory_order_relaxed);
        for (const auto &slot : registry.slots)
        {
            if (slot->session != session || !slot->current)
            {
                continue;
            }
            const Detail::ThreadState *const state = slot->state;
            const bool main = slot == registry.main;
            Lane lane;
            lane.name = slot->name;
            lane.main = main;
            // Acquire: what a thread wrote up to this count is there. It may still write the end of a scope behind it.
            const std::size_t written = state ? state->written.load(std::memory_order_acquire) : slot->written;
            lane.dropped = state ? state->dropped.load(std::memory_order_acquire) : slot->dropped;
            lane.firstDropTime = lane.dropped == 0 ? 0 : state ? state->firstDropTime : slot->firstDropTime;
            const std::size_t capacity = Capacity(registry.options, main);
            if (registry.options.keepNewest && written > capacity - kRingMargin)
            {
                lane.overwritten = true;
                const std::size_t first = written - (capacity - kRingMargin);
                lane.events.reserve(written - first);
                for (std::size_t i = first; i < written; ++i)
                {
                    lane.events.push_back(slot->current[i & (capacity - 1)]);
                }
            }
            else
            {
                lane.events.assign(slot->current.get(), slot->current.get() + written);
            }
            if (main)
            {
                recording.lanes.insert(recording.lanes.begin(), std::move(lane));
            }
            else
            {
                recording.lanes.push_back(std::move(lane));
            }
        }
        recording.gpuTimed = registry.gpuTimed;
        recording.gpuReason = registry.gpuReason;
        // A driver can offer timestamps that never move (Apple's virtual GPU does): that is no time of 0
        if (!registry.gpuFrames.empty() &&
            std::ranges::all_of(registry.gpuFrames, [](const GpuFrame &frame) { return frame.endNs == frame.marks[0].ns; }))
        {
            recording.gpuTimed = false;
            recording.gpuReason = "every time the GPU gave was 0: its clock stands still, or is too coarse for what was drawn";
        }
        if (recording.gpuTimed)
        {
            recording.lanes.push_back(GpuLane(registry, gpuFrame));
            if (recording.lanes.back().events.empty())
            {
                recording.gpuReason = "nothing was drawn while it recorded";
            }
        }
        std::vector<GpuFrame>().swap(registry.gpuFrames);
        // This thread's own buffer can go now. Another thread frees its own when it joins the next recording, or ends.
        if (slotOwner.slot && slotOwner.slot->session == session)
        {
            Detail::thread.session = 0;
            Detail::thread.events = nullptr;
            Detail::thread.capacity = 0;
            slotOwner.slot->current.reset();
        }
        std::erase_if(registry.slots, [](const auto &slot) { return slot->state == nullptr; });
        return recording;
    }

    std::uint32_t CurrentFrame() { return currentFrame.load(std::memory_order_relaxed); }

    std::uint64_t ClockNow() { return Now(); }

    void GpuTimed()
    {
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        if (registry.running)
        {
            registry.gpuTimed = true;
            registry.gpuReason.clear();
            registry.gpuFrames.reserve(kMaxGpuFrames);
        }
    }

    void GpuNotTimed(const std::string_view reason)
    {
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        if (registry.running)
        {
            registry.gpuTimed = false;
            registry.gpuReason = reason;
        }
    }

    void AddGpuFrame(const GpuFrame &frame)
    {
        // Once a frame: the lock is free, as nothing else takes it while recording but a new name or thread
        Registry &registry = TheRegistry();
        const std::scoped_lock lock(registry.mutex);
        if (registry.taken || !registry.gpuTimed)
        {
            return;
        }
        if (registry.gpuFrames.size() < kMaxGpuFrames)
        {
            registry.gpuFrames.push_back(frame);
        }
        else if (registry.options.keepNewest)
        {
            registry.gpuFrames[registry.gpuFramesSeen % kMaxGpuFrames] = frame;
        }
        ++registry.gpuFramesSeen;
    }

    OpenScope BeginScope(const NameId name, const ObjectId object)
    {
        if (name == 0 || !IsRecording(Level::Summary))
        {
            return {};
        }
        EnsureJoined();
        return Open(name, object);
    }

    void EndScope(const OpenScope &scope)
    {
        const std::uint64_t now = Now(); // and here first
        if (scope.session == 0 || scope.session != Detail::thread.session)
        {
            return;
        }
        const std::uint64_t bytes = Detail::thread.luaBytes - scope.luaBytes;
        Write(EventKind::End, scope.name,
              static_cast<std::uint32_t>(std::min<std::uint64_t>(bytes, std::numeric_limits<std::uint32_t>::max())), now);
    }

    void Sample(const NameId function, const std::uint32_t line)
    {
        if (function != 0 && IsRecording(Level::Functions))
        {
            EnsureJoined();
            Write(EventKind::Sample, function, line, Now());
        }
    }

    void ScopeCalls(const OpenScope &scope, const std::uint32_t calls)
    {
        if (scope.session != 0 && scope.session == Detail::thread.session)
        {
            Write(EventKind::Calls, 0, calls, 0);
        }
    }

    void Counter(const NameId name, const double value)
    {
        if (name != 0 && IsRecording())
        {
            EnsureJoined();
            Write(EventKind::Counter, name, 0, std::bit_cast<std::uint64_t>(value));
        }
    }

    void FrameBegin(const std::uint32_t frame)
    {
        currentFrame.store(frame, std::memory_order_relaxed);
        if (IsRecording(Level::Summary))
        {
            EnsureJoined();
            Write(EventKind::FrameBegin, 0, frame, Now());
        }
    }

    void FrameEnd()
    {
        if (IsRecording(Level::Summary))
        {
            EnsureJoined();
            Write(EventKind::FrameEnd, 0, 0, Now());
        }
    }
}

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * The profiler's recorder (issue #644, docs/profiler.html): what happened when, on every engine thread.
 *
 * A scope writes two fixed-size raw events, its begin and its end, into a buffer of its own thread, and nothing else:
 * no lock, no allocation, no file, no text. Nothing is added up while the game runs; tools/n2build reads the capture
 * afterwards (tools/n2build/lib/profile). When nothing is recorded a scope is one load and one branch, and in a build
 * without the recorder (N2ENGINE_USE_PROFILER=OFF) it is nothing.
 *
 * The recorder reads a clock and never hands a time back to the game, so the simulation is the same with it on or off.
 */
#ifndef N2ENGINE_PROFILER_ENABLED
#error "Link the profiler target (profiler/CMakeLists.txt): it defines N2ENGINE_PROFILER_ENABLED"
#endif

namespace N2Engine::Profiling
{
    /// How much is recorded. Summary: the sections of a frame (the scopes marked so). Detailed: every scope. Functions: also
    /// samples of the Lua function that runs.
    enum class Level : std::uint8_t
    {
        Off = 0,
        Summary = 1,
        Detailed = 2,
        Functions = 3,
    };
    [[nodiscard]] std::string_view ToString(Level level);
    /// The level of that name (ToString), if there is one
    [[nodiscard]] std::optional<Level> ReadLevel(std::string_view name);

    /// What a scope belongs to, for grouping in a report. ToString gives the name a capture uses; only add at the end.
    enum class Category : std::uint8_t
    {
        Frame,
        Script,
        System,
        Component,
        Physics,
        Animation,
        Particles,
        Navigation,
        UI,
        Audio,
        Render,
        Loading,
        Jobs,
        Lua,
        User,
        Plugin,
        Network,
        Host,
        Count,
    };
    [[nodiscard]] std::string_view ToString(Category category);

    /// A registered name; 0 is none
    using NameId = std::uint32_t;
    /// A registered object (what a script's scope ran for); 0 is none. Valid for one recording (Session).
    using ObjectId = std::uint32_t;

    struct NameInfo
    {
        Category category = Category::User;
        std::string name;
        /// Where it comes from, when that is a file of the game: "res://scripts/Enemy.lua", or with a line, "...:42"
        std::string source;
    };

    struct ObjectInfo
    {
        std::string id;
        std::string name;
    };

    enum class EventKind : std::uint32_t
    {
        /// name, and in `argument` the ObjectId (0: none)
        Begin = 1,
        /// The name of the scope that ends: a Lua error jumps over the ends of the scopes it leaves (Lua is C), and a reader
        /// closes those here. `argument`: the bytes Lua allocated between the begin and this, at most 2^32 - 1.
        End = 2,
        /// name; `time` holds the value, a double's bits
        Counter = 3,
        /// `argument`: the frame's number
        FrameBegin = 4,
        FrameEnd = 5,
        /// `argument`: how many calls the innermost open scope covers, when that is not 1
        Calls = 6,
        /// The Lua function that ran at this moment; `argument`: the line it was at
        Sample = 7,
    };

    /// 16 bytes, as they are in a capture file (little-endian)
    struct RawEvent
    {
        std::uint64_t time = 0;
        std::uint32_t kindAndName = 0; // the kind in the top 4 bits
        std::uint32_t argument = 0;
    };
    static_assert(sizeof(RawEvent) == 16);

    inline constexpr std::uint32_t kKindShift = 28;
    inline constexpr std::uint32_t kNameMask = (1u << kKindShift) - 1;
    /// Names and objects past these share one entry that says so: a script that makes names up cannot fill the memory
    inline constexpr std::size_t kMaxNames = 65536;
    inline constexpr std::size_t kMaxObjects = 65536;
    /// The longest name kept, in bytes
    inline constexpr std::size_t kMaxNameBytes = 128;

    struct StartOptions
    {
        Level level = Level::Detailed;
        /// Events the calling (main) thread's buffer and every other thread's hold: 16 bytes each. All of it is written to
        /// once before Start returns, so no page is first touched during the recording.
        std::size_t mainEvents = std::size_t{4} << 20;
        std::size_t threadEvents = std::size_t{1} << 19;
        /// Keep the newest events when a buffer is full, in place of the oldest (a recording that waits for a slow frame)
        bool keepNewest = false;
    };

    /// What one thread recorded
    struct Lane
    {
        std::string name;
        bool main = false;
        bool gpu = false;
        std::vector<RawEvent> events;
        /// Events that found the buffer full. The first of them came at firstDropTime: what follows it is incomplete.
        std::uint64_t dropped = 0;
        std::uint64_t firstDropTime = 0;
        /// With keepNewest: older events were overwritten
        bool overwritten = false;
    };

    struct Recording
    {
        Level level = Level::Off;
        std::uint64_t startTime = 0;
        std::uint64_t stopTime = 0;
        double ticksPerSecond = 1.0;
        /// The smallest step of the clock seen, in nanoseconds
        double clockStepNs = 0.0;
        /// What one scope costs on this machine: in all, and the part of it that lands inside the scope's own time
        double scopeNs = 0.0;
        double scopeInsideNs = 0.0;
        std::string clock;
        std::vector<Lane> lanes; // the main thread's first
        /// Whether the GPU was timed (then its lane is among them); if not, why
        bool gpuTimed = false;
        std::string gpuReason;
        std::vector<NameInfo> names;     // by NameId
        std::vector<ObjectInfo> objects; // by ObjectId
    };

    /// The most passes of one frame a renderer reports; what follows belongs to the last one
    inline constexpr std::size_t kMaxGpuMarks = 12;
    /// Frames of GPU times kept: the newest of them with keepNewest, else the first
    inline constexpr std::size_t kMaxGpuFrames = 16384;

    /// What the GPU did for one frame, in nanoseconds of the GPU's own clock: passes that follow one another
    struct GpuFrame
    {
        struct Mark
        {
            std::uint64_t ns = 0; ///< this pass began here, and the one before it ended
            NameId name = 0;
        };
        /// The frame that drew it (CurrentFrame when it was drawn)
        std::uint32_t frame = 0;
        std::uint32_t markCount = 0;
        std::array<Mark, kMaxGpuMarks> marks{};
        std::uint64_t endNs = 0;
        /**
         * How the GPU's clock lies to the CPU's: `cpuTicks` (ClockNow) and `gpuNs` were read at the same moment, or else
         * the CPU handed the work over at `cpuTicks`, so the GPU cannot have reached `gpuNs` before that.
         */
        std::uint64_t cpuTicks = 0;
        std::uint64_t gpuNs = 0;
        bool sameMoment = false;
    };

#if N2ENGINE_PROFILER_ENABLED
    inline constexpr bool kRecorderBuilt = true;

    /// Registers a name (or finds it). Takes a lock: keep the result.
    [[nodiscard]] NameId RegisterName(Category category, std::string_view name, std::string_view source = {});
    /// Registers an object for the recording in progress (Session). Takes a lock: keep the result for that session.
    [[nodiscard]] ObjectId RegisterObject(std::string_view id, std::string_view name);

    /// Names the calling thread's lane. A thread that records without a name is "Thread N".
    void NameThread(std::string_view name);

    /**
     * Begins a recording, on the thread that runs the frames. The buffers are made and touched, and the cost of a scope is
     * measured, before this returns. False when one is running already, or the memory cannot be had.
     */
    bool Start(const StartOptions &options);
    /// Ends it: from now on scopes record nothing. False when none is running. The events stay until Take or the next Start.
    bool Stop();
    /// What was recorded, once, after Stop
    [[nodiscard]] Recording Take();

    /// A name known at compile time: registered at its first recorded use
    class ScopeName
    {
    public:
        constexpr ScopeName(const Category category, const char *name) : _name(name), _category(category) {}
        ScopeName(const ScopeName &) = delete;
        ScopeName &operator=(const ScopeName &) = delete;
        [[nodiscard]] NameId Id()
        {
            const NameId id = _id.load(std::memory_order_relaxed);
            return id != 0 ? id : Register();
        }

    private:
        NameId Register();
        const char *_name;
        std::atomic<NameId> _id{0};
        Category _category;
    };

    namespace Detail
    {
        extern std::atomic<std::uint8_t> level;
        extern std::atomic<std::uint32_t> session;

        /// What a thread needs to record; plain data, so reading it costs no initialisation check
        struct ThreadState
        {
            RawEvent *events = nullptr;
            std::size_t mask = 0;     // keepNewest: capacity - 1, a power of two; else all ones
            std::size_t capacity = 0; // keepNewest: never reached
            std::atomic<std::size_t> written{0};
            std::atomic<std::uint64_t> dropped{0};
            std::uint64_t firstDropTime = 0;
            std::uint32_t session = 0;
            /// The bytes Lua's allocator handed out on this thread, ever (CountLuaBytes)
            std::uint64_t luaBytes = 0;
        };
        extern constinit thread_local ThreadState thread;

    }

    /// Whether scopes of this level are recorded now
    [[nodiscard]] inline bool IsRecording(const Level level = Level::Detailed)
    {
        return Detail::level.load(std::memory_order_relaxed) >= static_cast<std::uint8_t>(level);
    }
    /// The number of the recording in progress or of the last one: ObjectIds belong to it
    [[nodiscard]] inline std::uint32_t Session() { return Detail::session.load(std::memory_order_relaxed); }

    /// Counts what Lua's allocator hands out (always on: one addition)
    inline void CountLuaBytes(const std::size_t bytes) { Detail::thread.luaBytes += bytes; }
    [[nodiscard]] inline std::uint64_t LuaBytes() { return Detail::thread.luaBytes; }

    /**
     * An open scope, for code that cannot use a C++ block (Lua's Profiler.Begin, plugins). End it on the same thread, in the
     * reverse order of the begins.
     */
    struct OpenScope
    {
        std::uint32_t session = 0; // 0: not recorded
        NameId name = 0;
        std::uint64_t luaBytes = 0;
    };
    [[nodiscard]] OpenScope BeginScope(NameId name, ObjectId object = 0);
    void EndScope(const OpenScope &scope);
    /// The open scope covers this many calls (a run of components of one type). Before its end, with none open inside it.
    void ScopeCalls(const OpenScope &scope, std::uint32_t calls);

    /// The function that runs now, at `line` (Level::Functions)
    void Sample(NameId function, std::uint32_t line);

    /// The value of a counter in this frame; the last one of a frame counts
    void Counter(NameId name, double value);
    inline void Counter(ScopeName &name, const double value)
    {
        if (IsRecording())
        {
            Counter(name.Id(), value);
        }
    }

    /// The frame's bounds, on the thread that runs the frames
    void FrameBegin(std::uint32_t frame);
    void FrameEnd();
    /// The number FrameBegin was given last
    [[nodiscard]] std::uint32_t CurrentFrame();
    /// The recorder's clock, in its ticks (Recording::ticksPerSecond)
    [[nodiscard]] std::uint64_t ClockNow();

    /**
     * GPU times of the recording in progress (docs/profiler.html#gpu), from the thread that runs the frames. A renderer that
     * can time its passes says so once with GpuTimed, or why not with GpuNotTimed, and hands over each frame when its times
     * can be read, some frames later: until Take, in the order they were drawn.
     */
    void GpuTimed();
    void GpuNotTimed(std::string_view reason);
    void AddGpuFrame(const GpuFrame &frame);

    /// Times a block: from construction to destruction
    class Scope
    {
    public:
        explicit Scope(ScopeName &name, const Level level = Level::Detailed)
        {
            if (IsRecording(level))
            {
                _open = BeginScope(name.Id());
            }
        }
        /// `name` 0 records nothing: a caller that looks its name up does so only while IsRecording()
        explicit Scope(const NameId name, const ObjectId object = 0)
        {
            if (name != 0)
            {
                _open = BeginScope(name, object);
            }
        }
        ~Scope()
        {
            if (_open.session != 0)
            {
                EndScope(_open);
            }
        }
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;

    private:
        OpenScope _open;
    };

    /// The stages of a function, one after the other: each Next ends the one before it, and the destructor the last
    class ScopeSequence
    {
    public:
        ScopeSequence() = default;
        ~ScopeSequence() { Finish(); }
        ScopeSequence(const ScopeSequence &) = delete;
        ScopeSequence &operator=(const ScopeSequence &) = delete;
        void Next(ScopeName &name)
        {
            Finish();
            if (IsRecording())
            {
                _open = BeginScope(name.Id());
            }
        }
        void Finish()
        {
            if (_open.session != 0)
            {
                EndScope(_open);
                _open = {};
            }
        }

    private:
        OpenScope _open;
    };

    /// How many events the calling thread's buffer had no room for in this recording
    [[nodiscard]] inline std::uint64_t DroppedHere()
    {
        return Detail::thread.dropped.load(std::memory_order_relaxed);
    }
#else
    inline constexpr bool kRecorderBuilt = false;

    [[nodiscard]] constexpr NameId RegisterName(Category, std::string_view, std::string_view = {}) { return 0; }
    [[nodiscard]] constexpr ObjectId RegisterObject(std::string_view, std::string_view) { return 0; }
    constexpr void NameThread(std::string_view) {}
    constexpr bool Start(const StartOptions &) { return false; }
    constexpr bool Stop() { return false; }
    [[nodiscard]] inline Recording Take() { return {}; }

    class ScopeName
    {
    public:
        constexpr ScopeName(Category, const char *) {}
        [[nodiscard]] constexpr NameId Id() { return 0; }
    };

    [[nodiscard]] constexpr bool IsRecording(Level = Level::Detailed) { return false; }
    [[nodiscard]] constexpr std::uint32_t Session() { return 0; }
    constexpr void CountLuaBytes(std::size_t) {}
    [[nodiscard]] constexpr std::uint64_t LuaBytes() { return 0; }

    struct OpenScope
    {
        static constexpr std::uint32_t session = 0;
    };
    [[nodiscard]] constexpr OpenScope BeginScope(NameId, ObjectId = 0) { return {}; }
    constexpr void EndScope(const OpenScope &) {}
    constexpr void ScopeCalls(const OpenScope &, std::uint32_t) {}
    constexpr void Sample(NameId, std::uint32_t) {}
    constexpr void Counter(NameId, double) {}
    constexpr void Counter(ScopeName &, double) {}
    constexpr void FrameBegin(std::uint32_t) {}
    constexpr void FrameEnd() {}
    [[nodiscard]] constexpr std::uint32_t CurrentFrame() { return 0; }
    [[nodiscard]] constexpr std::uint64_t ClockNow() { return 0; }
    constexpr void GpuTimed() {}
    constexpr void GpuNotTimed(std::string_view) {}
    constexpr void AddGpuFrame(const GpuFrame &) {}

    class Scope
    {
    public:
        constexpr explicit Scope(ScopeName &, Level = Level::Detailed) {}
        constexpr explicit Scope(NameId, ObjectId = 0) {}
        // Not trivial, so that a scope nothing else reads is no unused variable
        constexpr ~Scope() {}
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;
    };

    class ScopeSequence
    {
    public:
        constexpr void Next(ScopeName &) {}
        constexpr void Finish() {}
    };

    [[nodiscard]] constexpr std::uint64_t DroppedHere() { return 0; }
#endif

    inline std::string_view ToString(const Level level)
    {
        switch (level)
        {
        case Level::Off: return "off";
        case Level::Summary: return "summary";
        case Level::Functions: return "functions";
        case Level::Detailed: break;
        }
        return "detailed";
    }

    inline std::optional<Level> ReadLevel(const std::string_view name)
    {
        for (const Level level : {Level::Summary, Level::Detailed, Level::Functions})
        {
            if (name == ToString(level))
            {
                return level;
            }
        }
        return std::nullopt;
    }

    inline std::string_view ToString(const Category category)
    {
        constexpr std::string_view names[] = {"frame",   "script", "system",  "component", "physics", "animation",
                                              "particles", "navigation", "ui", "audio",     "render",  "loading",
                                              "jobs",    "lua",    "user",    "plugin",    "network", "host"};
        static_assert(std::size(names) == static_cast<std::size_t>(Category::Count));
        const auto index = static_cast<std::size_t>(category);
        return index < std::size(names) ? names[index] : std::string_view{"user"};
    }
}

#define N2_PROFILE_JOIN_(a, b) a##b
#define N2_PROFILE_JOIN(a, b) N2_PROFILE_JOIN_(a, b)
/// The next stage of a ScopeSequence
#define N2_PROFILE_NEXT(sequence, category, text)                                                                        \
    do                                                                                                                   \
    {                                                                                                                    \
        static constinit ::N2Engine::Profiling::ScopeName n2ProfileStage{::N2Engine::Profiling::Category::category, text}; \
        (sequence).Next(n2ProfileStage);                                                                                 \
    } while (false)
/// Times the rest of the enclosing block: N2_PROFILE_SCOPE(Physics, "Physics step");
#define N2_PROFILE_SCOPE_AT(category, text, level)                                                                       \
    static constinit ::N2Engine::Profiling::ScopeName N2_PROFILE_JOIN(n2ProfileName, __LINE__){                          \
        ::N2Engine::Profiling::Category::category, text};                                                                \
    const ::N2Engine::Profiling::Scope N2_PROFILE_JOIN(n2ProfileScope, __LINE__){                                        \
        N2_PROFILE_JOIN(n2ProfileName, __LINE__), ::N2Engine::Profiling::Level::level}
#define N2_PROFILE_SCOPE(category, text) N2_PROFILE_SCOPE_AT(category, text, Detailed)

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <utility>
#include <string_view>

#include <profiler/Profiler.hpp>

namespace N2Engine::Diagnostics
{
    /// What to record, and until when. The first limit reached ends the recording; without one it runs until Stop.
    struct ProfileRequest
    {
        Profiling::Level level = Profiling::Level::Detailed;
        /// Frames that run before the recording begins (loading, caches filling). 0: it begins at once, so what the game
        /// loads before its first frame is in it.
        std::uint32_t warmupFrames = 0;
        std::uint32_t frames = 0; ///< 0: no limit
        double seconds = 0.0;     ///< of recording; 0: no limit
        /// End at the first frame whose work (the Tick) takes longer than this; 0: no such limit. The capture then holds
        /// that frame, framesBefore before it and framesAfter behind it.
        double slowerThanMs = 0.0;
        std::uint32_t framesBefore = 30;
        std::uint32_t framesAfter = 5;
        /// The memory for the events, 16 bytes each: Profiling::StartOptions
        std::size_t mainEvents = Profiling::StartOptions{}.mainEvents;
        std::size_t threadEvents = Profiling::StartOptions{}.threadEvents;
    };

    enum class ProfileState : std::uint8_t
    {
        Idle,
        WarmingUp,
        Recording,
        Finished, ///< Take has the capture
    };

    /// What ended a recording
    enum class ProfileEnd : std::uint8_t
    {
        Asked, ///< Stop, or the game quit
        Frames,
        Time,
        SlowFrame,
        /// The main thread's buffer was full: more frames would have held nothing
        BufferFull,
    };
    [[nodiscard]] std::string_view ToString(ProfileEnd end);

    /// A finished recording
    struct ProfileCapture
    {
        ProfileRequest request;
        ProfileEnd endedBy = ProfileEnd::Asked;
        std::uint32_t frames = 0;
        /// The frame that was slower than request.slowerThanMs, if that ended it
        std::optional<std::uint32_t> slowFrame;
        Profiling::Recording recording;
    };

    /**
     * One recording of the profiler at a time, frame by frame (docs/profiler.html). The host asks for it with Begin and takes
     * the capture when GetState says Finished; Application::Tick calls BeginFrame and EndFrame. While it runs nothing is
     * added up, written or sent.
     */
    class ProfileRecorder
    {
    public:
        /// False, and why, when one is running, the request makes no sense, or this build has no recorder
        bool Begin(const ProfileRequest &request, std::string &error);
        /// Ends the one that is running (or warming up, which then recorded nothing)
        void Stop();
        /// Forgets a finished capture that nobody took, and ends a running recording
        void Discard();

        [[nodiscard]] ProfileState GetState() const { return _state; }
        /// The frames recorded so far, or while warming up those that went by
        [[nodiscard]] std::uint32_t GetFrames() const { return _frames; }
        [[nodiscard]] const ProfileRequest &GetRequest() const { return _request; }
        /// The finished capture, once
        [[nodiscard]] std::optional<ProfileCapture> Take();

        /**
         * What has the GPU timed with a recording: `start` runs once it has begun, and says in the recorder whether it is
         * timed (Profiling::GpuTimed); `stop` once it has ended, and hands over the times still outstanding.
         */
        void SetGpuTimer(std::function<void()> start, std::function<void()> stop)
        {
            _startGpu = std::move(start);
            _stopGpu = std::move(stop);
        }

        /// A frame begins; `frame` is its number when the host counts them itself, else they are counted from 1
        void BeginFrame(std::optional<std::uint32_t> frame);
        void EndFrame();

    private:
        using Clock = std::chrono::steady_clock;
        bool StartNow();
        void Finish(ProfileEnd end);

        std::function<void()> _startGpu;
        std::function<void()> _stopGpu;
        ProfileRequest _request;
        ProfileState _state = ProfileState::Idle;
        ProfileEnd _endedBy = ProfileEnd::Asked;
        std::uint32_t _frames = 0;
        std::uint32_t _frame = 0;
        bool _frameOpen = false;
        std::optional<std::uint32_t> _slowFrame;
        std::uint32_t _framesAfterSlow = 0;
        Clock::time_point _started{};
        Clock::time_point _frameStarted{};
    };

    /// Where a capture was made, for its header
    struct ProfileEnvironment
    {
        std::string engineVersion;
        std::string build; ///< "Debug", "Release"
        std::string platform;
        std::string architecture;
        /// The program: "player", "server", "editor"
        std::string host;
        std::string game;
        std::string scene;
        std::string renderer;
        std::string device; ///< the GPU, when the renderer knows it
        int width = 0;
        int height = 0;
        bool headless = false;
        /// Off, on, or empty when it is the system's choice
        std::optional<bool> vsync;
        int maxFrameRate = 0;
        /// Seconds each frame advanced the game by; 0: by the time it took
        double fixedFrameSeconds = 0.0;
        double fixedTimestep = 0.0;
        /// The name of the file the game's input came from; empty: from its player
        std::string input;
        unsigned workers = 0;
        unsigned logicalCores = 0;
    };

    /// The capture file's version (docs/profiler.html#format). A reader refuses a newer major one.
    inline constexpr std::uint32_t ProfileFormatMajor = 1;
    inline constexpr std::uint32_t ProfileFormatMinor = 1;

    /// Writes the capture file. Slow (the whole recording goes through it): after the recording only.
    void WriteProfileCapture(std::ostream &stream, const ProfileCapture &capture, const ProfileEnvironment &environment);
    /// The same to a file, through one beside it, so a file with this name is always whole. An error's text, or empty.
    [[nodiscard]] std::string WriteProfileCapture(const std::filesystem::path &file, const ProfileCapture &capture,
                                                  const ProfileEnvironment &environment);
}

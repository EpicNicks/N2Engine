#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>
#include <profiler/Profiler.hpp>

#include "engine/diagnostics/ProfileOptions.hpp"
#include "engine/diagnostics/ProfileRecorder.hpp"

// The profiler's recorder, its frame logic and its capture file (issue #644, docs/profiler.html). What a capture means is
// tested with the module that reads it: tests/n2build
using namespace N2Engine;
using namespace N2Engine::Diagnostics;
namespace P = N2Engine::Profiling;

namespace
{
    P::EventKind KindOf(const P::RawEvent &event)
    {
        return static_cast<P::EventKind>(event.kindAndName >> P::kKindShift);
    }

    /// "B:a E:a ...": the kinds and names of a lane, without what the recorder's own calibration or the engine added
    std::string Text(const P::Recording &recording, const P::Lane &lane)
    {
        std::string text;
        for (const P::RawEvent &event : lane.events)
        {
            const std::string &name = recording.names[event.kindAndName & P::kNameMask].name;
            text += text.empty() ? "" : " ";
            switch (KindOf(event))
            {
            case P::EventKind::Begin: text += "B:" + name; break;
            case P::EventKind::End: text += "E:" + name; break;
            case P::EventKind::Counter: text += "C:" + name; break;
            case P::EventKind::FrameBegin: text += "F" + std::to_string(event.argument); break;
            case P::EventKind::FrameEnd: text += "f"; break;
            case P::EventKind::Calls: text += "x" + std::to_string(event.argument); break;
            }
        }
        return text;
    }

    P::StartOptions Small(const std::size_t events = 1 << 14)
    {
        P::StartOptions options;
        options.mainEvents = events;
        options.threadEvents = events;
        return options;
    }

    class ProfilerTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!P::kRecorderBuilt)
            {
                GTEST_SKIP() << "built with N2ENGINE_USE_PROFILER=OFF";
            }
        }
        void TearDown() override
        {
            P::Stop();
            (void)P::Take();
        }
    };
}

TEST_F(ProfilerTest, ScopesAreWrittenInTheOrderTheyHappen)
{
    const P::NameId outer = P::RegisterName(P::Category::Script, "outer", "res://a.lua");
    ASSERT_EQ(P::RegisterName(P::Category::Script, "outer", "res://a.lua"), outer);
    ASSERT_NE(P::RegisterName(P::Category::Script, "outer", "res://b.lua"), outer);
    {
        const P::Scope before(outer); // nothing records
    }
    ASSERT_TRUE(P::Start(Small()));
    ASSERT_FALSE(P::Start(Small())) << "one is running";
    P::FrameBegin(7);
    {
        const P::Scope a(outer, P::RegisterObject("id-1", "Enemy"));
        N2_PROFILE_SCOPE(Physics, "inner");
        P::CountLuaBytes(48);
    }
    P::Counter(outer, 2.5);
    P::FrameEnd();
    ASSERT_TRUE(P::Stop());
    {
        const P::Scope after(outer);
    }
    const P::Recording recording = P::Take();
    ASSERT_FALSE(recording.lanes.empty());
    const P::Lane &main = recording.lanes.front();
    EXPECT_TRUE(main.main);
    EXPECT_EQ(Text(recording, main), "F7 B:outer B:inner E:inner E:outer C:outer f");
    EXPECT_EQ(main.dropped, 0u);
    ASSERT_EQ(main.events.size(), 7u);
    ASSERT_LT(main.events[1].argument, recording.objects.size());
    EXPECT_EQ(recording.objects[main.events[1].argument].name, "Enemy");
    EXPECT_EQ(main.events[3].argument, 48u);
    EXPECT_EQ(main.events[4].argument, 48u);
    EXPECT_EQ(std::bit_cast<double>(main.events[5].time), 2.5);
    EXPECT_LE(main.events[1].time, main.events[2].time);
    EXPECT_LE(main.events[3].time, main.events[4].time);
    EXPECT_GT(recording.ticksPerSecond, 0.0);
    EXPECT_GT(recording.scopeNs, 0.0);
    EXPECT_LE(recording.scopeInsideNs, recording.scopeNs);
}

TEST_F(ProfilerTest, SummaryLeavesDetailedScopesOut)
{
    P::StartOptions options = Small();
    options.level = P::Level::Summary;
    ASSERT_TRUE(P::Start(options));
    {
        N2_PROFILE_SCOPE_AT(Frame, "section", Summary);
        N2_PROFILE_SCOPE(Frame, "detail");
    }
    P::Stop();
    const P::Recording recording = P::Take();
    EXPECT_EQ(Text(recording, recording.lanes.front()), "B:section E:section");
}

TEST_F(ProfilerTest, EveryThreadHasItsOwnLane)
{
#if defined(N2ENGINE_PLATFORM_WEB) && !defined(__EMSCRIPTEN_PTHREADS__)
    GTEST_SKIP() << "The single-threaded web build cannot start threads";
#endif
    const P::NameId name = P::RegisterName(P::Category::Jobs, "loop");
    ASSERT_TRUE(P::Start(Small()));
    std::thread([name] {
        P::NameThread("Test worker");
        const P::Scope scope(name);
    }).join();
    P::Stop();
    const P::Recording recording = P::Take();
    bool found = false;
    for (const P::Lane &lane : recording.lanes)
    {
        if (lane.name == "Test worker")
        {
            found = true;
            EXPECT_FALSE(lane.main);
            EXPECT_EQ(Text(recording, lane), "B:loop E:loop") << "a thread that ended keeps what it recorded";
        }
    }
    EXPECT_TRUE(found);
}

TEST_F(ProfilerTest, AFullBufferKeepsTheOldestAndCountsTheRest)
{
    const P::NameId name = P::RegisterName(P::Category::User, "many");
    ASSERT_TRUE(P::Start(Small(8192)));
    for (int i = 0; i < 20000; ++i)
    {
        const P::Scope scope(name);
    }
    EXPECT_GT(P::DroppedHere(), 0u);
    P::Stop();
    const P::Recording recording = P::Take();
    const P::Lane &main = recording.lanes.front();
    EXPECT_EQ(main.events.size() + main.dropped, 40000u);
    EXPECT_GE(main.firstDropTime, main.events.back().time);
    EXPECT_FALSE(main.overwritten);
}

TEST_F(ProfilerTest, ARingKeepsTheNewest)
{
    const P::NameId name = P::RegisterName(P::Category::User, "many");
    P::StartOptions options = Small(8192);
    options.keepNewest = true;
    ASSERT_TRUE(P::Start(options));
    for (std::uint32_t i = 1; i <= 20000; ++i)
    {
        P::FrameBegin(i);
        P::FrameEnd();
    }
    P::Stop();
    const P::Recording recording = P::Take();
    const P::Lane &main = recording.lanes.front();
    EXPECT_TRUE(main.overwritten);
    EXPECT_EQ(main.dropped, 0u);
    ASSERT_GE(main.events.size(), 4096u);
    EXPECT_EQ(main.events[main.events.size() - 2].argument, 20000u);
    for (std::size_t i = 1; i < main.events.size(); ++i)
    {
        ASSERT_LE(main.events[i - 1].time, main.events[i].time) << "oldest first";
    }
    (void)name;
}

TEST_F(ProfilerTest, ARecordingEndsAfterItsWarmUpAndItsFrames)
{
    ProfileRecorder recorder;
    ProfileRequest request;
    request.warmupFrames = 2;
    request.frames = 3;
    request.mainEvents = request.threadEvents = 8192;
    std::string error;
    ASSERT_TRUE(recorder.Begin(request, error)) << error;
    EXPECT_FALSE(recorder.Begin(request, error));
    EXPECT_FALSE(error.empty());
    int frames = 0;
    while (recorder.GetState() != ProfileState::Finished && frames < 100)
    {
        recorder.BeginFrame(std::nullopt);
        recorder.EndFrame();
        ++frames;
    }
    EXPECT_EQ(frames, 5);
    const auto capture = recorder.Take();
    ASSERT_TRUE(capture.has_value());
    EXPECT_EQ(capture->frames, 3u);
    EXPECT_EQ(capture->endedBy, ProfileEnd::Frames);
    EXPECT_FALSE(recorder.Take().has_value()) << "once";
    EXPECT_EQ(recorder.GetState(), ProfileState::Idle);
}

TEST_F(ProfilerTest, ASlowFrameEndsARecordingAndKeepsTheFramesAroundIt)
{
    ProfileRecorder recorder;
    ProfileRequest request;
    request.slowerThanMs = 40.0;
    request.framesBefore = 4;
    request.framesAfter = 2;
    request.mainEvents = request.threadEvents = 8192;
    std::string error;
    ASSERT_TRUE(recorder.Begin(request, error)) << error;
    for (std::uint32_t frame = 1; frame <= 50 && recorder.GetState() != ProfileState::Finished; ++frame)
    {
        recorder.BeginFrame(frame);
        if (frame == 20)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
        recorder.EndFrame();
    }
    const auto capture = recorder.Take();
    ASSERT_TRUE(capture.has_value());
    EXPECT_EQ(capture->endedBy, ProfileEnd::SlowFrame);
    ASSERT_TRUE(capture->slowFrame.has_value());
    // A loaded machine may make an earlier frame the slow one
    ASSERT_LE(*capture->slowFrame, 20u);
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    for (const P::RawEvent &event : capture->recording.lanes.front().events)
    {
        if (KindOf(event) == P::EventKind::FrameBegin)
        {
            first = first == 0 ? event.argument : first;
            last = event.argument;
        }
    }
    EXPECT_EQ(last, *capture->slowFrame + 2);
    EXPECT_EQ(first, *capture->slowFrame > 4 ? *capture->slowFrame - 4 : 1);
}

TEST_F(ProfilerTest, StoppingWhileWarmingUpRecordsNothing)
{
    ProfileRecorder recorder;
    ProfileRequest request;
    request.warmupFrames = 10;
    std::string error;
    ASSERT_TRUE(recorder.Begin(request, error)) << error;
    recorder.BeginFrame(1);
    recorder.EndFrame();
    recorder.Stop();
    EXPECT_FALSE(recorder.Take().has_value());
}

TEST_F(ProfilerTest, TheCaptureFileIsAHeaderAndTheEvents)
{
    ProfileRecorder recorder;
    ProfileRequest request;
    request.frames = 2;
    request.mainEvents = request.threadEvents = 8192;
    std::string error;
    ASSERT_TRUE(recorder.Begin(request, error)) << error;
    const P::NameId name = P::RegisterName(P::Category::Script, "On\"Update", "res://scripts/\xC3\xA9.lua");
    for (int i = 0; i < 2; ++i)
    {
        recorder.BeginFrame(std::nullopt);
        {
            const P::Scope scope(name, P::RegisterObject("id", "Enemy"));
        }
        recorder.EndFrame();
    }
    const auto capture = recorder.Take();
    ASSERT_TRUE(capture.has_value());
    ProfileEnvironment environment;
    environment.host = "player";
    environment.game = "Test";
    environment.fixedFrameSeconds = 0.5;
    std::ostringstream stream;
    WriteProfileCapture(stream, *capture, environment);
    const std::string file = stream.str();

    ASSERT_GE(file.size(), 16u);
    EXPECT_EQ(file.substr(0, 8), "N2PROF\r\n");
    std::uint32_t major = 0;
    std::uint32_t headerBytes = 0;
    std::memcpy(&major, file.data() + 8, 4);
    std::memcpy(&headerBytes, file.data() + 12, 4);
    EXPECT_EQ(major, 1u);
    EXPECT_EQ((16 + headerBytes) % 16, 0u) << "events are aligned for the readers";
    const auto header = nlohmann::json::parse(file.substr(16, headerBytes));
    EXPECT_EQ(header["format"], "n2prof");
    EXPECT_EQ(header["game"]["name"], "Test");
    EXPECT_EQ(header["settings"]["fixedFrameSeconds"], 0.5);
    EXPECT_EQ(header["recording"]["frames"], 2);
    EXPECT_EQ(header["recording"]["endedBy"], "frames");
    const auto &lane = header["lanes"][0];
    EXPECT_EQ(lane["kind"], "main");
    EXPECT_EQ(lane["events"], 8);
    std::size_t events = 0;
    for (const auto &each : header["lanes"])
    {
        events += each["events"].get<std::size_t>();
    }
    EXPECT_EQ(file.size(), 16 + headerBytes + events * 16);
    bool found = false;
    for (const auto &entry : header["names"])
    {
        found = found || (entry["name"] == "On\"Update" && entry["source"] == "res://scripts/\xC3\xA9.lua" &&
                          entry["category"] == "script" && entry["id"] == name);
    }
    EXPECT_TRUE(found);
    // Times are from the start of the recording
    P::RawEvent first;
    std::memcpy(&first, file.data() + 16 + headerBytes + lane["offset"].get<std::size_t>(), sizeof(first));
    EXPECT_EQ(KindOf(first), P::EventKind::FrameBegin);
    EXPECT_LT(static_cast<double>(first.time), header["recording"]["ticksPerSecond"].get<double>() * 5.0);
}

namespace
{
    P::GpuFrame GpuFrameOf(const std::uint32_t number, const P::NameId pass, const std::uint64_t beginNs,
                           const std::uint64_t endNs)
    {
        P::GpuFrame frame;
        frame.frame = number;
        frame.markCount = 1;
        frame.marks[0] = {beginNs, pass};
        frame.endNs = endNs;
        frame.gpuNs = beginNs;
        return frame;
    }
    double MsSinceStart(const P::Recording &recording, const std::uint64_t time)
    {
        return static_cast<double>(time - recording.startTime) * 1000.0 / recording.ticksPerSecond;
    }
}

TEST_F(ProfilerTest, AGpuClockThatStandsStillIsNotATimeOfZero)
{
    const P::NameId scene = P::RegisterName(P::Category::Render, "Scene");
    const auto record = [&](const std::uint64_t lastFrameNs)
    {
        EXPECT_TRUE(P::Start(Small()));
        P::GpuTimed();
        P::AddGpuFrame(GpuFrameOf(1, scene, 5'000, 5'000));
        P::AddGpuFrame(GpuFrameOf(2, scene, 5'000, 5'000 + lastFrameNs));
        EXPECT_TRUE(P::Stop());
        return P::Take();
    };
    const P::Recording still = record(0);
    EXPECT_FALSE(still.gpuTimed);
    EXPECT_NE(still.gpuReason, "");
    EXPECT_TRUE(std::ranges::none_of(still.lanes, &P::Lane::gpu));
    // A coarse clock: one frame with a time is enough
    const P::Recording coarse = record(65'536);
    EXPECT_TRUE(coarse.gpuTimed);
    EXPECT_TRUE(std::ranges::any_of(coarse.lanes, &P::Lane::gpu));
}

TEST_F(ProfilerTest, GpuFramesBecomeALaneOnTheCpusClock)
{
    const P::NameId scene = P::RegisterName(P::Category::Render, "Scene");
    const P::NameId ui = P::RegisterName(P::Category::UI, "UI pass");
    ASSERT_TRUE(P::Start(Small()));
    P::GpuTimed();
    P::FrameBegin(41);
    EXPECT_EQ(P::CurrentFrame(), 41u);
    P::FrameEnd();
    const std::uint64_t given = P::ClockNow();
    // The GPU's clock began long ago. It took up the second frame at once and the first 3 ms late, so the second one says
    // how the clocks lie to each other
    constexpr std::uint64_t kGpu = 5'000'000'000'000;
    P::GpuFrame first = GpuFrameOf(41, scene, kGpu + 3'000'000, kGpu + 5'000'000);
    first.cpuTicks = given;
    first.markCount = 2;
    first.marks[1] = {kGpu + 4'500'000, ui};
    P::GpuFrame second = GpuFrameOf(42, scene, kGpu + 4'000'000, kGpu + 7'000'000);
    second.cpuTicks = given;
    second.gpuNs = kGpu;
    ASSERT_TRUE(P::Stop());
    P::AddGpuFrame(first); // what is outstanding at the end still counts
    P::AddGpuFrame(second);
    const P::Recording recording = P::Take();
    P::AddGpuFrame(second); // and nothing after it
    EXPECT_TRUE(recording.gpuTimed);
    ASSERT_GE(recording.lanes.size(), 2u);
    const P::Lane &gpu = recording.lanes.back();
    ASSERT_TRUE(gpu.gpu);
    EXPECT_EQ(Text(recording, gpu), "F41 B:GPU frame B:Scene E:Scene B:UI pass E:UI pass E:GPU frame f "
                                    "F42 B:GPU frame B:Scene E:Scene E:GPU frame f");
    const double at = MsSinceStart(recording, given);
    EXPECT_NEAR(MsSinceStart(recording, gpu.events[0].time), at + 3.0, 0.01);
    EXPECT_NEAR(MsSinceStart(recording, gpu.events[4].time), at + 4.5, 0.01);
    EXPECT_NEAR(MsSinceStart(recording, gpu.events[7].time), at + 5.0, 0.01);
    EXPECT_NEAR(MsSinceStart(recording, gpu.events[8].time), at + 5.0, 0.01) << "the time both were on the GPU counts once";
    EXPECT_NEAR(MsSinceStart(recording, gpu.events.back().time), at + 7.0, 0.01);
}

TEST_F(ProfilerTest, GpuClocksReadTogetherPlaceTheFrame)
{
    const P::NameId scene = P::RegisterName(P::Category::Render, "Scene");
    ASSERT_TRUE(P::Start(Small()));
    P::GpuTimed();
    P::GpuFrame frame = GpuFrameOf(1, scene, 9'000'000, 10'000'000);
    frame.cpuTicks = P::ClockNow();
    frame.gpuNs = 2'000'000;
    frame.sameMoment = true;
    P::AddGpuFrame(frame);
    ASSERT_TRUE(P::Stop());
    const P::Recording recording = P::Take();
    ASSERT_TRUE(recording.lanes.back().gpu);
    EXPECT_NEAR(MsSinceStart(recording, recording.lanes.back().events.front().time),
                MsSinceStart(recording, frame.cpuTicks) + 7.0, 0.01);
}

TEST_F(ProfilerTest, AGpuThatIsNotTimedSaysWhy)
{
    ASSERT_TRUE(P::Start(Small()));
    P::GpuNotTimed("no timestamps here");
    P::AddGpuFrame(GpuFrameOf(1, 1, 1, 2));
    ASSERT_TRUE(P::Stop());
    P::Recording recording = P::Take();
    EXPECT_FALSE(recording.gpuTimed);
    EXPECT_EQ(recording.gpuReason, "no timestamps here");
    EXPECT_FALSE(recording.lanes.back().gpu);

    ASSERT_TRUE(P::Start(Small()));
    P::GpuTimed();
    ASSERT_TRUE(P::Stop());
    recording = P::Take();
    EXPECT_TRUE(recording.gpuTimed);
    EXPECT_NE(recording.gpuReason, "") << "timed, but nothing was drawn";
}

TEST(ProfileOptionsTest, AreReadFromACommandLine)
{
    const std::vector<std::string_view> args{"--profile", "a.n2prof", "--warmup=5", "--profile-seconds", "2.5",
                                             "--profile-level", "summary", "--profile-memory", "2", "--other"};
    ProfileOptions options;
    std::size_t i = 0;
    for (; i < args.size(); ++i)
    {
        const auto taken = ParseProfileOption(args, i, options);
        ASSERT_TRUE(taken.has_value()) << taken.error();
        if (!*taken)
        {
            break;
        }
    }
    EXPECT_EQ(args[i], "--other");
    EXPECT_EQ(options.file, "a.n2prof");
    EXPECT_EQ(options.request.warmupFrames, 5u);
    EXPECT_EQ(options.request.seconds, 2.5);
    EXPECT_EQ(options.request.level, P::Level::Summary);
    EXPECT_EQ(options.request.mainEvents, (std::size_t{2} << 20) / 16);
    EXPECT_TRUE(CheckProfileOptions(options).empty());
}

TEST(ProfileOptionsTest, AreReadFromOneTextOnADevice)
{
    const auto plain = ParseProfileText("", "a.n2prof");
    ASSERT_TRUE(plain.has_value()) << plain.error();
    EXPECT_EQ(plain->request.frames, 600u);
    EXPECT_EQ(plain->request.warmupFrames, 60u);
    EXPECT_EQ(plain->file, "a.n2prof");
    const auto given = ParseProfileText("  --frames=30 --warmup 0  --profile-level functions ", "a.n2prof");
    ASSERT_TRUE(given.has_value()) << given.error();
    EXPECT_EQ(given->request.frames, 30u);
    EXPECT_EQ(given->request.warmupFrames, 0u);
    EXPECT_EQ(given->request.level, P::Level::Functions);
    EXPECT_EQ(ParseProfileText("--profile-seconds 2", "a.n2prof")->request.frames, 0u);
    for (const std::string_view bad : {"--frames", "--frames 0", "--renderer software", "frames 30", "--profile /elsewhere.n2prof"})
    {
        EXPECT_FALSE(ParseProfileText(bad, "a.n2prof").has_value()) << bad;
    }
}

TEST(ProfileOptionsTest, RefuseWhatMakesNoSense)
{
    const auto error = [](const std::vector<std::string_view> &args)
    {
        ProfileOptions options;
        std::size_t i = 0;
        const auto taken = ParseProfileOption(args, i, options);
        return taken ? CheckProfileOptions(options) : taken.error();
    };
    EXPECT_NE(error({"--profile"}), "");
    EXPECT_NE(error({"--profile", "--headless"}), "");
    EXPECT_NE(error({"--warmup", "-1"}), "");
    EXPECT_NE(error({"--profile-seconds", "nan"}), "");
    EXPECT_NE(error({"--profile-level", "everything"}), "");
    EXPECT_NE(error({"--profile-level", "off"}), "") << "a name of the enum, but no level to record at";
    EXPECT_EQ(error({"--profile", "a.n2prof", "--profile-level", "functions"}), "");
    EXPECT_NE(error({"--warmup", "3"}).find("--profile"), std::string::npos) << "needs --profile";
    EXPECT_EQ(error({"--profile=x"}), "");
}

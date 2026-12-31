#include <gtest/gtest.h>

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
    EXPECT_NE(error({"--warmup", "3"}).find("--profile"), std::string::npos) << "needs --profile";
    EXPECT_EQ(error({"--profile=x"}), "");
}

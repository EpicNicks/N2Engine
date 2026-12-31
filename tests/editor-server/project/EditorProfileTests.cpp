#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/Protocol.hpp>
#include <engine/Application.hpp>
#include <engine/Time.hpp>
#include <engine/Window.hpp>
#include <engine/config/ApplicationOptions.hpp>
#include <engine/io/ProjectFile.hpp>
#include <engine/io/ResourceLoader.hpp>
#include <engine/io/ResourceUUID.hpp>
#include <engine/sceneManagement/SceneManager.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;
namespace fs = std::filesystem;

// StartProfile, StopProfile and GetProfile (issue #644, protocol 1.54.0; docs/editor.html#profile) through
// EditorServer::ExecuteCommand: a play host stepped while it records, and the capture read in chunks. What a capture means is
// tested with the module that reads it (tools/n2build/profile.test.mjs), the recorder in tests/engine/diagnostics.
namespace
{
    constexpr uint8_t OkType = static_cast<uint8_t>(ResponseType::Ok);
    constexpr uint8_t SceneInfoType = static_cast<uint8_t>(ResponseType::SceneInfo);
    constexpr uint8_t EntityCreatedType = static_cast<uint8_t>(ResponseType::EntityCreated);
    constexpr uint8_t PlaySnapshotType = static_cast<uint8_t>(ResponseType::PlaySnapshot);
    constexpr uint8_t FrameDataType = static_cast<uint8_t>(ResponseType::FrameData);
    constexpr uint8_t ProfileType = static_cast<uint8_t>(ResponseType::Profile);

    struct Frame
    {
        uint8_t type = 0xEE;
        std::vector<uint8_t> payload;

        [[nodiscard]] std::string Text() const { return {payload.begin(), payload.end()}; }
    };

    Frame Execute(EditorServer &server, CommandType type, const std::vector<uint8_t> &payload = {})
    {
        const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(type), payload);
        BufferReader r(frame);
        Frame out;
        out.type = r.ReadU8();
        const auto body = r.ReadBytes(r.ReadU32());
        out.payload.assign(body.begin(), body.end());
        EXPECT_FALSE(r.HasData()) << "trailing bytes after the response payload";
        return out;
    }

    std::vector<uint8_t> Strings(std::initializer_list<std::string> values)
    {
        BufferWriter w;
        for (const std::string &value : values)
            w.WriteString(value);
        return w.Release();
    }

    std::vector<uint8_t> U32Payload(const uint32_t value)
    {
        BufferWriter w;
        w.WriteU32(value);
        return w.Release();
    }

    std::vector<uint8_t> BoolPayload(const bool value)
    {
        BufferWriter w;
        w.WriteBool(value);
        return w.Release();
    }

    struct Answer
    {
        json info;
        std::string data;
    };

    Answer Decode(const Frame &response)
    {
        EXPECT_EQ(response.type, ProfileType) << response.Text();
        if (response.type != ProfileType)
        {
            return {json{{"ok", false}, {"state", ""}}, {}};
        }
        BufferReader r(response.payload);
        Answer answer;
        answer.info = ReadJson(r);
        const auto data = r.ReadBytes(r.Remaining());
        answer.data.assign(data.begin(), data.end());
        return answer;
    }

    json Start(EditorServer &server, const json &options)
    {
        BufferWriter w;
        WriteJson(w, options);
        return Decode(Execute(server, CommandType::StartProfile, w.Release())).info;
    }

    Answer Get(EditorServer &server, const uint32_t id, const uint32_t offset, const uint32_t maxBytes)
    {
        BufferWriter w;
        w.WriteU32(id);
        w.WriteU32(offset);
        w.WriteU32(maxBytes);
        return Decode(Execute(server, CommandType::GetProfile, w.Release()));
    }

    json State(EditorServer &server) { return Get(server, 0, 0, 0).info; }

    /// The header of a capture file: its JSON
    json Header(const std::string &capture)
    {
        const std::size_t begin = capture.find('{');
        EXPECT_NE(begin, std::string::npos);
        std::size_t depth = 0;
        bool text = false;
        for (std::size_t i = begin; i < capture.size(); ++i)
        {
            const char c = capture[i];
            if (text)
            {
                i += c == '\\' ? 1 : 0;
                text = c != '"';
            }
            else if (c == '"')
            {
                text = true;
            }
            else if (c == '{')
            {
                ++depth;
            }
            else if (c == '}' && --depth == 0)
            {
                return json::parse(capture.substr(begin, i + 1 - begin));
            }
        }
        return json::object();
    }

    /// A project with a scene of three objects, a headless software renderer, and two servers: `server` edits, and `play`
    /// becomes the play host
    class EditorProfileTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
            _base = fs::temp_directory_path() / "n2-editor-profile-test" / info->name();
            std::error_code error;
            fs::remove_all(_base, error);

            const auto created = IO::CreateProject(_base / "Profile Game");
            ASSERT_TRUE(created) << created.error().message;
            _project = *created;
            _root = fs::canonical(_base / "Profile Game");
            IO::ResourceUUID::Initialize(_project.projectId);
            IO::ResourceLoader::Instance().Initialize(_root, _project.UserDataPath(_base / "user"));

            Config::ApplicationOptions options;
            options.physicsBackend = Config::ApplicationOptions::PhysicsBackend::PHYSX;
            options.renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
            options.isHeadless = true;
            Window &window = Application::GetInstance().GetWindow();
            ASSERT_TRUE(window.InitWindow(options)) << window.GetInitError();
            Application::GetInstance().Set3DPhysicsBackend(nullptr);
            Time::SetTimeScale(1.0f);
            ASSERT_TRUE(Time::SetFixedTimestep(0.02));

            server.SetProject(_root, _project);
            const Frame made = Execute(server, CommandType::NewScene, Strings({"res://scenes/Profile.scene", "Profile Test"}));
            ASSERT_EQ(made.type, SceneInfoType) << made.Text();
            Create("First");
            Create("Second");
            Create("Third");
        }

        void TearDown() override
        {
            play.reset();
            IO::ResourceLoader::Instance().SetReadOnly(false);
            (void)Execute(server, CommandType::NewScene, Strings({"", "Empty"}));
            Application::GetInstance().GetWindow().Shutdown();
            std::error_code error;
            fs::remove_all(_base.parent_path(), error);
        }

        void Create(const std::string &name)
        {
            BufferWriter w;
            w.WriteString(name);
            w.WriteString("");
            w.WriteI32(-1);
            w.WriteString("Empty");
            const Frame created = Execute(server, CommandType::CreateEntityEx, w.Release());
            EXPECT_EQ(created.type, EntityCreatedType) << created.Text();
        }

        /// Makes `play` a play host for the open scene's snapshot, paused, with a 16x12 viewport
        void StartPlayingPaused()
        {
            const Frame snapshot = Execute(server, CommandType::WritePlaySnapshot, Strings({""}));
            ASSERT_EQ(snapshot.type, PlaySnapshotType) << snapshot.Text();
            BufferReader r(snapshot.payload);
            const std::string file = r.ReadString();
            play = std::make_unique<EditorServer>();
            play->SetProject(_root, _project);
            const auto entered = play->EnterPlayMode(fs::path(std::u8string(file.begin(), file.end())));
            ASSERT_TRUE(entered) << entered.error();
            BufferWriter size;
            size.WriteI32(16);
            size.WriteI32(12);
            ASSERT_EQ(Execute(*play, CommandType::SetViewportSize, size.Release()).type, OkType);
            ASSERT_EQ(Execute(*play, CommandType::SetPaused, BoolPayload(true)).type, OkType);
        }

        Frame Step(const uint32_t frames) { return Execute(*play, CommandType::Step, U32Payload(frames)); }

        EditorServer server;
        std::unique_ptr<EditorServer> play;

    private:
        fs::path _base;
        fs::path _root;
        IO::ProjectFile _project;
    };
}

TEST(EditorProfileProtocolTest, AreReadsOfAPlayHostAndNotAnExtensions)
{
    EXPECT_EQ(static_cast<uint8_t>(CommandType::StartProfile), 0xB6);
    EXPECT_EQ(static_cast<uint8_t>(CommandType::GetProfile), 0xB8);
    EXPECT_EQ(static_cast<uint8_t>(ResponseType::Profile), 0x37);
    for (const CommandType command : {CommandType::StartProfile, CommandType::StopProfile, CommandType::GetProfile})
    {
        EXPECT_TRUE(EditorServer::IsReadCommand(static_cast<uint8_t>(command)));
        EXPECT_FALSE(EditorServer::IsEditOnlyCommand(static_cast<uint8_t>(command)));
    }
    EXPECT_TRUE(EditorServer::IsPolledCommand(static_cast<uint8_t>(CommandType::GetProfile)));
    const std::vector<std::string> capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::find(capabilities.begin(), capabilities.end(), "profiler"), capabilities.end());
}

TEST(EditorProfileProtocolTest, OptionsAreCheckedByName)
{
    const auto request = HostProfile::ParseOptions({{"level", "summary"}, {"warmupFrames", 3}, {"frames", 10}, {"memoryMb", 1}});
    ASSERT_TRUE(request.has_value()) << request.error();
    EXPECT_EQ(request->level, Profiling::Level::Summary);
    EXPECT_EQ(HostProfile::ParseOptions({{"level", "functions"}})->level, Profiling::Level::Functions);
    EXPECT_EQ(request->warmupFrames, 3u);
    EXPECT_EQ(request->frames, 10u);
    EXPECT_EQ(request->mainEvents, (std::size_t{1} << 20) / 16);
    EXPECT_TRUE(HostProfile::ParseOptions(json::object()).has_value());

    for (const json &bad : {json::array(), json{{"frame", 10}}, json{{"frames", -1}}, json{{"frames", 1.5}}, json{{"frames", "10"}},
                            json{{"level", "all"}}, json{{"level", 3}}, json{{"memoryMb", 0}}, json{{"memoryMb", 100000}}, json{{"seconds", -1}}})
    {
        EXPECT_FALSE(HostProfile::ParseOptions(bad).has_value()) << bad.dump();
    }
}

TEST_F(EditorProfileTest, AnEditHostHasNoFramesToRecord)
{
    BufferWriter w;
    WriteJson(w, json::object());
    EXPECT_EQ(Execute(server, CommandType::StartProfile, w.Release()).type, static_cast<uint8_t>(ResponseType::Error));
    EXPECT_EQ(Execute(server, CommandType::StopProfile).type, static_cast<uint8_t>(ResponseType::Error));
}

TEST_F(EditorProfileTest, ARecordingOfSteppedFramesIsReadInChunks)
{
    if (!Profiling::kRecorderBuilt)
    {
        GTEST_SKIP() << "built without the recorder";
    }
    StartPlayingPaused();
    EXPECT_EQ(State(*play).at("state"), "idle");
    EXPECT_FALSE(Get(*play, 0, 0, 16).info.at("ok").get<bool>()) << "nothing to read";

    const json started = Start(*play, {{"warmupFrames", 2}, {"frames", 5}});
    ASSERT_TRUE(started.at("ok").get<bool>()) << started.dump();
    EXPECT_EQ(started.at("state"), "warmup");
    EXPECT_FALSE(Start(*play, json::object()).at("ok").get<bool>()) << "one at a time";

    ASSERT_EQ(Step(4).type, OkType);
    EXPECT_EQ(State(*play).at("state"), "recording");
    ASSERT_EQ(Execute(*play, CommandType::RenderFrame).type, FrameDataType);
    ASSERT_EQ(Step(10).type, OkType);

    const json ready = State(*play);
    EXPECT_EQ(ready.at("state"), "ready");
    EXPECT_EQ(ready.at("frames"), 5);
    EXPECT_EQ(ready.at("endedBy"), "frames");
    EXPECT_EQ(ready.at("id"), started.at("id"));
    const auto size = ready.at("size").get<std::size_t>();
    ASSERT_GT(size, 100u);

    std::string capture;
    while (capture.size() < size)
    {
        const Answer chunk = Get(*play, ready.at("id").get<uint32_t>(), static_cast<uint32_t>(capture.size()), 1000);
        ASSERT_TRUE(chunk.info.at("ok").get<bool>()) << chunk.info.dump();
        ASSERT_EQ(chunk.info.at("offset"), capture.size());
        ASSERT_FALSE(chunk.data.empty());
        capture += chunk.data;
    }
    EXPECT_EQ(capture.size(), size);
    EXPECT_TRUE(Get(*play, 0, static_cast<uint32_t>(size), 1000).data.empty()) << "the end";
    EXPECT_FALSE(Get(*play, 0, static_cast<uint32_t>(size) + 1, 1000).info.at("ok").get<bool>());

    const json header = Header(capture);
    EXPECT_EQ(header.at("game").at("host"), "editor");
    EXPECT_EQ(header.at("game").at("name"), "Profile Game");
    EXPECT_DOUBLE_EQ(header.at("settings").at("fixedFrameSeconds").get<double>(), 0.02) << "every frame was a step";
    std::vector<std::string> names;
    for (const json &name : header.at("names"))
    {
        names.push_back(name.at("name").get<std::string>());
    }
    EXPECT_NE(std::ranges::find(names, "Editor command RenderFrame"), names.end()) << "drawing for the editor has a name";
    EXPECT_NE(std::ranges::find(names, "Read back the picture"), names.end());
}

TEST_F(EditorProfileTest, StopEndsItAndTheNextOneTakesItsPlace)
{
    if (!Profiling::kRecorderBuilt)
    {
        GTEST_SKIP() << "built without the recorder";
    }
    StartPlayingPaused();
    ASSERT_TRUE(Start(*play, json::object()).at("ok").get<bool>());
    ASSERT_EQ(Step(3).type, OkType);
    const json stopped = Decode(Execute(*play, CommandType::StopProfile)).info;
    EXPECT_EQ(stopped.at("state"), "ready");
    EXPECT_EQ(stopped.at("frames"), 3);
    EXPECT_EQ(stopped.at("endedBy"), "asked");

    ASSERT_TRUE(Start(*play, {{"warmupFrames", 100}}).at("ok").get<bool>());
    EXPECT_FALSE(Get(*play, stopped.at("id").get<uint32_t>(), 0, 16).info.at("ok").get<bool>()) << "a newer one took its place";
    const json forgotten = Decode(Execute(*play, CommandType::StopProfile)).info;
    EXPECT_EQ(forgotten.at("state"), "idle") << "it was still warming up";

    // A host that goes away while it records leaves the recorder free
    ASSERT_TRUE(Start(*play, json::object()).at("ok").get<bool>());
    play.reset();
    EXPECT_EQ(Application::GetInstance().GetProfileRecorder().GetState(), Diagnostics::ProfileState::Idle);
}

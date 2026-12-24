#include <gtest/gtest.h>

#include <algorithm>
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

// GetDecisions through EditorServer::ExecuteCommand (issue #563, protocol 1.50.0, docs/decisions.html#editor). The play host is a
// second EditorServer in this process, as in EditorPlayTests.cpp.
namespace
{
    constexpr uint8_t OkType = static_cast<uint8_t>(ResponseType::Ok);
    constexpr uint8_t PlaySnapshotType = static_cast<uint8_t>(ResponseType::PlaySnapshot);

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

    /// The answer's JSON, or null for an error, whose text is in `error`
    json Answer(EditorServer &server, const CommandType type, const std::vector<uint8_t> &payload, const ResponseType expected,
                std::string *error = nullptr)
    {
        const Frame response = Execute(server, type, payload);
        if (error != nullptr)
        {
            *error = response.type == static_cast<uint8_t>(ResponseType::Error) ? response.Text() : "";
        }
        if (response.type != static_cast<uint8_t>(expected))
        {
            EXPECT_NE(error, nullptr) << response.Text();
            return nullptr;
        }
        BufferReader r(response.payload);
        json value = ReadJson(r);
        EXPECT_FALSE(r.HasData()) << "trailing bytes";
        return value;
    }

    constexpr const char *kScript = R"(
        local Guard = {}
        Guard.__index = Guard
        function Guard:OnAttach()
            self.machine = StateMachine.New(self, { initial = "patrol", states = { patrol = {}, chase = {} } })
        end
        function Guard:OnUpdate(dt) self.machine:Update(0.125) end
        return Guard
    )";

    constexpr const char *kObject = "3f2504e0-4f89-41d3-9a0c-0305e82c3301";

    /// A project with a script and a scene of one object that has it, a headless software renderer, and two servers: `server`
    /// edits, and `play` becomes the play host
    class EditorDecisionsTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
            _base = fs::temp_directory_path() / "n2-editor-decisions-test" / info->name();
            std::error_code error;
            fs::remove_all(_base, error);

            const auto created = IO::CreateProject(_base / "Decisions Game");
            ASSERT_TRUE(created) << created.error().message;
            _project = *created;
            _root = fs::canonical(_base / "Decisions Game");
            fs::create_directories(_root / "assets" / "scripts");
            std::ofstream(_root / "assets" / "scripts" / "Guard.lua") << kScript;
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
            const json component = {{"type", "LuaComponent"}, {"data", {{"scriptPath", "res://scripts/Guard.lua"}}}};
            const json object = {{"uuid", kObject}, {"name", "Guard"}, {"tag", "Untagged"}, {"layer", 0}, {"isActive", true},
                                 {"components", json::array({component})}, {"children", json::array()}};
            const json scene = {{"name", "Decisions"}, {"rootGameObjects", json::array({object})}};
            const Frame loaded = Execute(server, CommandType::LoadScene, Strings({scene.dump()}));
            ASSERT_NE(loaded.type, static_cast<uint8_t>(ResponseType::Error)) << loaded.Text();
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

        /// The component's id on a host: a scene file without one gets an id when it is loaded
        static std::string ScriptOf(EditorServer &host)
        {
            const Frame found = Execute(host, CommandType::GetEntity, Strings({kObject}));
            EXPECT_EQ(found.type, static_cast<uint8_t>(ResponseType::EntityData)) << found.Text();
            if (found.type != static_cast<uint8_t>(ResponseType::EntityData))
            {
                return {};
            }
            BufferReader r(found.payload);
            const json entity = ReadJson(r);
            for (const json &component : entity.at("components"))
            {
                if (component.at("type") == "LuaComponent")
                {
                    return component.at("uuid");
                }
            }
            ADD_FAILURE() << "no script: " << entity;
            return {};
        }

        static json Decisions(EditorServer &host, const std::string &component, std::string *error = nullptr)
        {
            return Answer(host, CommandType::GetDecisions, Strings({kObject, component}), ResponseType::Decisions, error);
        }

        /// Makes `play` a play host for the open scene's snapshot, paused, with a 16x12 viewport
        void StartPlayingPaused()
        {
            const Frame snapshot = Execute(server, CommandType::WritePlaySnapshot, Strings({""}));
            ASSERT_EQ(snapshot.type, PlaySnapshotType) << snapshot.Text();
            BufferReader r(snapshot.payload);
            const std::string file = r.ReadString();
            play = std::make_unique<EditorServer>();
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

TEST(EditorDecisionsProtocolTest, ItIsAPolledRead)
{
    const auto type = static_cast<uint8_t>(CommandType::GetDecisions);
    EXPECT_TRUE(EditorServer::IsReadCommand(type));
    EXPECT_TRUE(EditorServer::IsPolledCommand(type));
    EXPECT_FALSE(EditorServer::IsEditOnlyCommand(type));
}

TEST_F(EditorDecisionsTest, NothingRunsInASceneThatIsEdited)
{
    EXPECT_EQ(Decisions(server, ScriptOf(server)), json::array());
}

TEST_F(EditorDecisionsTest, APlayHostSaysWhatTheScriptIsIn)
{
    StartPlayingPaused();
    ASSERT_EQ(Step(3).type, OkType);
    const json all = Decisions(*play, ScriptOf(*play));
    ASSERT_EQ(all.size(), 1u) << all;
    EXPECT_EQ(all[0].at("kind"), "stateMachine");
    EXPECT_EQ(all[0].at("state"), "patrol");
    EXPECT_FALSE(all[0].contains("field"));
    ASSERT_EQ(all[0].at("states").size(), 2u);
    EXPECT_EQ(all[0].at("states")[1].at("active"), true);
}

TEST_F(EditorDecisionsTest, AnotherComponentIsAnError)
{
    const Frame added = Execute(server, CommandType::AddComponent, Strings({kObject, "BoxCollider"}));
    ASSERT_EQ(added.type, static_cast<uint8_t>(ResponseType::ComponentAdded)) << added.Text();
    BufferReader r(added.payload);
    std::string error;
    EXPECT_TRUE(Decisions(server, r.ReadString(), &error).is_null());
    EXPECT_NE(error.find("not a LuaComponent"), std::string::npos) << error;
    EXPECT_TRUE(Decisions(server, "nothing", &error).is_null());
}

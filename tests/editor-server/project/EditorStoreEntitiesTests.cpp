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

// The entities of a scene's store through EditorServer::ExecuteCommand (issue #563, protocol 1.48.0, docs/entities.html#editor):
// the component types on a host that edits, and listing, reading and setting entities on a play host. The play host is a second
// EditorServer in this process, as in EditorPlayTests.cpp.
namespace
{
    constexpr uint8_t OkType = static_cast<uint8_t>(ResponseType::Ok);
    constexpr uint8_t SceneInfoType = static_cast<uint8_t>(ResponseType::SceneInfo);
    constexpr uint8_t EntityCreatedType = static_cast<uint8_t>(ResponseType::EntityCreated);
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

    json List(EditorServer &server, const json &components, const uint32_t most = 100, std::string *error = nullptr)
    {
        BufferWriter w;
        WriteJson(w, components);
        w.WriteU32(most);
        return Answer(server, CommandType::ListStoreEntities, w.Release(), ResponseType::StoreEntityList, error);
    }

    json Get(EditorServer &server, const json &entities, std::string *error = nullptr)
    {
        BufferWriter w;
        WriteJson(w, entities);
        return Answer(server, CommandType::GetStoreEntities, w.Release(), ResponseType::StoreEntities, error);
    }

    json Set(EditorServer &server, const std::string &entity, const std::string &component, const json &value,
             std::string *error = nullptr)
    {
        BufferWriter w;
        w.WriteString(entity);
        w.WriteString(component);
        WriteJson(w, value);
        return Answer(server, CommandType::SetStoreEntityComponent, w.Release(), ResponseType::StoreEntities, error);
    }

    constexpr const char *kSystem = R"(
        return {
            stage = "fixed",
            writes = { "Kelvin" },
            components = { Kelvin = { degrees = 20.0, warm = { type = "bool", default = true } } },
            update = function(chunk, dt) end
        }
    )";

    /// A project with an entity system in Lua and a scene of one object that becomes an entity, a headless software renderer, and two servers: `server` edits, and `play`
    /// becomes the play host
    class EditorStoreEntitiesTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
            _base = fs::temp_directory_path() / "n2-editor-store-entities-test" / info->name();
            std::error_code error;
            fs::remove_all(_base, error);

            const auto created = IO::CreateProject(_base / "Store Game");
            ASSERT_TRUE(created) << created.error().message;
            _project = *created;
            _root = fs::canonical(_base / "Store Game");
            fs::create_directories(_root / "assets" / "entity-systems");
            std::ofstream(_root / "assets" / "entity-systems" / "heat.lua") << kSystem;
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
            const Frame made = Execute(server, CommandType::NewScene, Strings({"res://scenes/Store.scene", "Store Test"}));
            ASSERT_EQ(made.type, SceneInfoType) << made.Text();
            const std::string object = Create("Stove");
            const Frame added = Execute(server, CommandType::AddComponent, Strings({object, "EntityObject"}));
            ASSERT_EQ(added.type, static_cast<uint8_t>(ResponseType::ComponentAdded)) << added.Text();
            BufferReader r(added.payload);
            BufferWriter w;
            w.WriteString(object);
            w.WriteString(r.ReadString());
            WriteJson(w, json{{"_components", {{"Kelvin", {{"degrees", 300}}}}}});
            const Frame set = Execute(server, CommandType::SetComponentFields, w.Release());
            ASSERT_EQ(set.type, static_cast<uint8_t>(ResponseType::ComponentData)) << set.Text();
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

        std::string Create(const std::string &name)
        {
            BufferWriter w;
            w.WriteString(name);
            w.WriteString("");
            w.WriteI32(-1);
            w.WriteString("Empty");
            const Frame created = Execute(server, CommandType::CreateEntityEx, w.Release());
            EXPECT_EQ(created.type, EntityCreatedType) << created.Text();
            BufferReader r(created.payload);
            return r.ReadString();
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

TEST(EditorStoreEntitiesProtocolTest, TheReadsArePolledAndOnlyTheSetWrites)
{
    for (const CommandType type :
         {CommandType::GetEntityComponentTypes, CommandType::ListStoreEntities, CommandType::GetStoreEntities})
    {
        EXPECT_TRUE(EditorServer::IsReadCommand(static_cast<uint8_t>(type)));
        EXPECT_TRUE(EditorServer::IsPolledCommand(static_cast<uint8_t>(type)));
    }
    const auto set = static_cast<uint8_t>(CommandType::SetStoreEntityComponent);
    EXPECT_FALSE(EditorServer::IsReadCommand(set)) << "a viewer may not";
    EXPECT_FALSE(EditorServer::IsEditOnlyCommand(set)) << "a play host is where it is for";
}

TEST_F(EditorStoreEntitiesTest, AnEditingHostKnowsTheTypesAndHasNoEntities)
{
    const json info = Answer(server, CommandType::GetEntityComponentTypes, {}, ResponseType::EntityComponentTypes);
    ASSERT_TRUE(info.is_object());
    EXPECT_TRUE(info.at("problems").empty()) << info.at("problems");
    std::vector<std::string> names;
    json kelvin;
    for (const json &type : info.at("types"))
    {
        names.push_back(type.at("typeName"));
        if (names.back() == "Kelvin")
        {
            kelvin = type;
        }
    }
    EXPECT_TRUE(std::ranges::is_sorted(names));
    EXPECT_NE(std::ranges::find(names, "Position"), names.end());
    ASSERT_TRUE(kelvin.is_object()) << "described by a Lua file of the project";
    EXPECT_EQ(kelvin.at("defaults"), (json{{"degrees", 20.0}, {"warm", true}}));

    const json list = List(server, json::array());
    ASSERT_TRUE(list.is_object());
    EXPECT_EQ(list.at("total"), 0) << "the object is one until the scene runs";
    EXPECT_EQ(Get(server, json::array({"0:1"})), json::array());
    std::string error;
    EXPECT_TRUE(Set(server, "0:1", "Kelvin", true, &error).is_null());
    EXPECT_NE(error.find("no entity"), std::string::npos) << error;
}

TEST_F(EditorStoreEntitiesTest, APlayHostListsReadsAndSetsThem)
{
    StartPlayingPaused();
    ASSERT_EQ(Step(2).type, OkType);
    const json list = List(*play, json::array({"Kelvin"}));
    ASSERT_TRUE(list.is_object());
    ASSERT_EQ(list.at("matching"), 1);
    EXPECT_EQ(list.at("open"), true);
    ASSERT_EQ(list.at("entities").size(), 1u);
    const std::string entity = list.at("entities")[0];

    const json read = Get(*play, json::array({entity, "4000:1"}));
    ASSERT_EQ(read.size(), 1u) << "one that is not there is left out";
    EXPECT_EQ(read[0].at("entity"), entity);
    EXPECT_EQ(read[0].at("components").at("Kelvin"), (json{{"degrees", 300.0}, {"warm", true}}));

    const json set = Set(*play, entity, "Kelvin", {{"degrees", 5}});
    ASSERT_EQ(set.size(), 1u);
    EXPECT_EQ(set[0].at("components").at("Kelvin"), (json{{"degrees", 5.0}, {"warm", true}}));
    ASSERT_EQ(Step(2).type, OkType);
    EXPECT_EQ(Get(*play, json::array({entity}))[0].at("components").at("Kelvin").at("degrees"), 5.0);
}

TEST_F(EditorStoreEntitiesTest, WhatIsMalformedIsAnError)
{
    StartPlayingPaused();
    ASSERT_EQ(Step(1).type, OkType);
    std::string error;
    EXPECT_TRUE(List(*play, json{{"a", 1}}, 10, &error).is_null());
    EXPECT_TRUE(List(*play, json::array({5}), 10, &error).is_null());
    EXPECT_TRUE(List(*play, json::array({"Kelwin"}), 10, &error).is_null());
    EXPECT_NE(error.find("Kelwin"), std::string::npos) << error;
    EXPECT_TRUE(Get(*play, "0:1", &error).is_null());
    EXPECT_TRUE(Get(*play, json::array({"zero"}), &error).is_null());
    EXPECT_TRUE(Get(*play, json(std::vector<std::string>(257, "0:1")), &error).is_null());
    const std::string entity = List(*play, json::array({"Kelvin"})).at("entities")[0];
    EXPECT_TRUE(Set(*play, entity, "Kelvin", {{"degres", 5}}, &error).is_null());
    EXPECT_NE(error.find("degres"), std::string::npos) << error;
    EXPECT_TRUE(Set(*play, "zero", "Kelvin", true, &error).is_null());
}

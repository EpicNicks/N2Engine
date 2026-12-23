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
#include <engine/Window.hpp>
#include <engine/config/ApplicationOptions.hpp>
#include <engine/io/ProjectFile.hpp>
#include <engine/io/ResourceLoader.hpp>
#include <engine/io/ResourceUUID.hpp>
#include <engine/navigation/NavMesh.hpp>
#include <engine/sceneManagement/SceneManager.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;
namespace fs = std::filesystem;

// BakeNavMesh and GetNavMesh through EditorServer::ExecuteCommand (issue #563, protocol 1.49.0, docs/navigation.html#editor)
namespace
{
    struct Frame
    {
        uint8_t type = 0xEE;
        std::vector<uint8_t> payload;

        [[nodiscard]] std::string Text() const { return {payload.begin(), payload.end()}; }
        [[nodiscard]] bool Is(const ResponseType expected) const { return type == static_cast<uint8_t>(expected); }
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

    struct Ground
    {
        json info;
        std::vector<float> numbers;
    };

    /// A project with a scene of a floor of 10 by 10 and an object with a NavMeshSurface, in a headless software window
    class EditorNavMeshTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!AI::NavMesh::IsInBuild())
            {
                GTEST_SKIP() << "this build has no navigation module";
            }
            const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
            _base = fs::temp_directory_path() / "n2-editor-nav-mesh-test" / info->name();
            std::error_code error;
            fs::remove_all(_base, error);

            const auto created = IO::CreateProject(_base / "Nav Game");
            ASSERT_TRUE(created) << created.error().message;
            _root = fs::canonical(_base / "Nav Game");
            IO::ResourceUUID::Initialize(created->projectId);
            IO::ResourceLoader::Instance().Initialize(_root, created->UserDataPath(_base / "user"));

            Config::ApplicationOptions options;
            options.physicsBackend = Config::ApplicationOptions::PhysicsBackend::PHYSX;
            options.renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
            options.isHeadless = true;
            Window &window = Application::GetInstance().GetWindow();
            ASSERT_TRUE(window.InitWindow(options)) << window.GetInitError();
            _window = true;
            Application::GetInstance().Set3DPhysicsBackend(nullptr);

            server.SetProject(_root, *created);
            const Frame made = Execute(server, CommandType::NewScene, Strings({"res://scenes/Nav.scene", "Nav Test"}));
            ASSERT_TRUE(made.Is(ResponseType::SceneInfo)) << made.Text();
            _floor = Create("Floor");
            _box = Add(_floor, "BoxCollider");
            Set(_floor, _box, {{"_halfExtents", {{"x", 5}, {"y", 0.5}, {"z", 5}}}});
            _object = Create("Ground");
            _surface = Add(_object, "NavMeshSurface");
        }

        void TearDown() override
        {
            if (!_window)
            {
                return;
            }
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
            EXPECT_TRUE(created.Is(ResponseType::EntityCreated)) << created.Text();
            BufferReader r(created.payload);
            return r.ReadString();
        }

        std::string Add(const std::string &object, const std::string &type)
        {
            const Frame added = Execute(server, CommandType::AddComponent, Strings({object, type}));
            EXPECT_TRUE(added.Is(ResponseType::ComponentAdded)) << added.Text();
            BufferReader r(added.payload);
            return r.ReadString();
        }

        void Set(const std::string &object, const std::string &component, const json &values)
        {
            BufferWriter w;
            w.WriteString(object);
            w.WriteString(component);
            WriteJson(w, values);
            const Frame set = Execute(server, CommandType::SetComponentFields, w.Release());
            EXPECT_TRUE(set.Is(ResponseType::ComponentData)) << set.Text();
        }

        json Fields()
        {
            const Frame got = Execute(server, CommandType::GetComponent, Strings({_object, _surface}));
            BufferReader r(got.payload);
            return ReadJson(r);
        }

        Frame Bake(const std::string &component, const std::string &path = "", const bool overwrite = false)
        {
            BufferWriter w;
            w.WriteString(component == _surface ? _object : _floor);
            w.WriteString(component);
            w.WriteString(path);
            w.WriteBool(overwrite);
            return Execute(server, CommandType::BakeNavMesh, w.Release());
        }

        /// The path that a bake answered
        std::string Baked(const std::string &path = "", const bool overwrite = false)
        {
            const Frame baked = Bake(_surface, path, overwrite);
            EXPECT_TRUE(baked.Is(ResponseType::AssetCreated)) << baked.Text();
            if (!baked.Is(ResponseType::AssetCreated))
            {
                return "";
            }
            BufferReader r(baked.payload);
            const std::string file = r.ReadString();
            EXPECT_EQ(Fields().at("navMesh"), r.ReadString());
            return file;
        }

        Ground Get(const uint32_t most = 1000)
        {
            BufferWriter w;
            w.WriteString(_object);
            w.WriteString(_surface);
            w.WriteU32(most);
            const Frame got = Execute(server, CommandType::GetNavMesh, w.Release());
            EXPECT_TRUE(got.Is(ResponseType::NavMesh)) << got.Text();
            BufferReader r(got.payload);
            Ground ground;
            ground.info = ReadJson(r);
            while (r.HasData())
            {
                ground.numbers.push_back(r.ReadF32());
            }
            return ground;
        }

        EditorServer server;
        fs::path _base;
        fs::path _root;
        std::string _floor;
        std::string _box;
        std::string _object;
        std::string _surface;
        bool _window = false;
    };
}

TEST_F(EditorNavMeshTest, ABakeWritesAFileSetsTheFieldAndCanBeUndone)
{
    EXPECT_EQ(Get().info, (json{{"path", ""}, {"tiles", 0}, {"polygons", 0}, {"triangles", 0}}));
    EXPECT_EQ(Baked(), "res://navigation/Nav_Test.navmesh");
    EXPECT_TRUE(fs::is_regular_file(_root / "assets" / "navigation" / "Nav_Test.navmesh"));

    const Ground ground = Get();
    EXPECT_EQ(ground.info.at("path"), "res://navigation/Nav_Test.navmesh");
    ASSERT_GT(ground.info.at("triangles").get<int>(), 0);
    ASSERT_EQ(ground.numbers.size(), ground.info.at("triangles").get<std::size_t>() * 9);
    for (std::size_t i = 0; i < ground.numbers.size(); i += 3)
    {
        EXPECT_NEAR(ground.numbers[i + 1], 0.5f, 0.2f);
        EXPECT_LE(std::abs(ground.numbers[i]), 4.7f);
        EXPECT_LE(std::abs(ground.numbers[i + 2]), 4.7f);
    }
    EXPECT_EQ(Get(1).numbers.size(), 9u);
    EXPECT_EQ(Get(1).info, ground.info);

    const Frame undone = Execute(server, CommandType::Undo);
    EXPECT_FALSE(undone.Is(ResponseType::Error)) << undone.Text();
    EXPECT_EQ(Get().info.at("triangles"), 0);
    EXPECT_TRUE(fs::is_regular_file(_root / "assets" / "navigation" / "Nav_Test.navmesh"));
    const Frame redone = Execute(server, CommandType::Redo);
    EXPECT_FALSE(redone.Is(ResponseType::Error)) << redone.Text();
    EXPECT_EQ(Get().info, ground.info);
}

TEST_F(EditorNavMeshTest, BakingAgainTakesTheSceneAsItIsNowIntoTheSameFile)
{
    const std::string file = Baked();
    const auto widest = [this]
    {
        const Ground ground = Get();
        return ground.numbers.empty() ? 0.0f : *std::ranges::max_element(ground.numbers);
    };
    EXPECT_LT(widest(), 5);
    Set(_floor, _box, {{"_halfExtents", {{"x", 20}, {"y", 0.5}, {"z", 5}}}});
    EXPECT_LT(widest(), 5) << "a file does not follow the scene by itself";
    EXPECT_EQ(Baked(), file);
    EXPECT_GT(widest(), 19);
    // A second surface does not take the first one's file
    _object = Create("Second");
    _surface = Add(_object, "NavMeshSurface");
    EXPECT_EQ(Baked(), "res://navigation/Nav_Test_2.navmesh");
}

TEST_F(EditorNavMeshTest, AnotherFileIsOnlyReplacedWhenAsked)
{
    EXPECT_EQ(Baked("res://levels/one.navmesh"), "res://levels/one.navmesh");
    std::ofstream(_root / "assets" / "levels" / "two.navmesh") << "not a mesh";
    EXPECT_NE(Bake(_surface, "res://levels/two.navmesh").Text().find("already exists"), std::string::npos);
    EXPECT_EQ(Get().info.at("path"), "res://levels/one.navmesh");
    EXPECT_EQ(Baked("res://levels/two.navmesh", true), "res://levels/two.navmesh");
    EXPECT_EQ(Get().info.at("path"), "res://levels/two.navmesh");
}

TEST_F(EditorNavMeshTest, WhatCannotBeBakedChangesNothing)
{
    for (const std::string path : {"res://levels/one.txt", "res://../one.navmesh", "levels/one.navmesh", "user://one.navmesh"})
    {
        EXPECT_TRUE(Bake(_surface, path).Is(ResponseType::Error)) << path;
    }
    EXPECT_NE(Bake(_box).Text().find("not a NavMeshSurface"), std::string::npos);
    EXPECT_TRUE(Bake("nothing").Is(ResponseType::Error));
    // Nothing to stand on
    const Frame removed = Execute(server, CommandType::RemoveComponent, Strings({_floor, _box}));
    ASSERT_TRUE(removed.Is(ResponseType::Ok)) << removed.Text();
    EXPECT_TRUE(Bake(_surface).Is(ResponseType::Error));
    EXPECT_FALSE(fs::exists(_root / "assets" / "navigation"));
    EXPECT_TRUE(Fields().at("navMesh").is_null() || Fields().at("navMesh") == "");
}

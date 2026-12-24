// What native plugins reach of a project (issue #563 stages N1 and N4; docs/scripting-lua.html#native-spawn and
// #native-engine-components): prefabs, and the fields of scripts. The rest is in ../plugins/PluginReachTests.cpp.

#define N2_PLUGIN_STATIC 1
#include <n2plugin.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <math/UUID.hpp>
#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/prefabs/Prefab.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
namespace fs = std::filesystem;

namespace n2luareach
{
    std::function<void(const n2::Object &)> g_script;

    struct Probe final : n2::Component
    {
        static constexpr const char *Name = "Probe";
        static void Describe(n2::Fields<Probe> &) {}
        void OnUpdate(double)
        {
            if (g_script)
            {
                g_script(Self());
            }
        }
    };
}

N2_PLUGIN_ENTRY(n2luareach)
{
    return n2::RegisterPlugin(host, info, error, error_capacity, "n2luareach", "1",
                              [](n2::Plugin &plugin) { plugin.Add<n2luareach::Probe>(); });
}

namespace
{
    template <typename Work>
    int CodeOf(const Work &work)
    {
        try
        {
            work();
        }
        catch (const n2::Error &error)
        {
            return error.Code();
        }
        return N2_OK;
    }

    class LuaPluginReachTest : public ::testing::Test
    {
    protected:
        static inline fs::path s_root;

        static void SetUpTestSuite()
        {
            ASSERT_TRUE(Scripting::LuaRuntime::Instance().Initialize());
            if (Plugins::PluginRegistry::Instance().Find("n2luareach") == nullptr)
            {
                const auto loaded = Plugins::PluginRegistry::Instance().Register(&n2_plugin_init_n2luareach, "n2luareach");
                ASSERT_TRUE(loaded.has_value()) << loaded.error();
            }
        }

        static void WriteText(const std::string &relative, const std::string &text)
        {
            const fs::path path = s_root / "assets" / relative;
            fs::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << text;
        }

        void SetUp() override
        {
            s_root = fs::temp_directory_path() /
                     (std::string("n2engine_lua_plugin_reach_") +
                      ::testing::UnitTest::GetInstance()->current_test_info()->name());
            std::error_code ec;
            fs::remove_all(s_root, ec);

            const GameObject::Ptr enemy = GameObject::Create("Enemy");
            enemy->CreatePositionable();
            enemy->GetPositionable()->SetLocalPosition(Math::Vector3{1.0f, 2.0f, 3.0f});
            enemy->AddChild(GameObject::Create("Eye"), false);
            WriteText("prefabs/enemy.prefab", Prefab("Enemy", enemy).Serialize().dump());
            WriteText("scripts/Unit.lua", R"(
                local Unit = {}
                Unit.__index = Unit
                Unit.SerializableFields = {
                    health = 100,
                    label = "unit",
                    fast = false,
                    home = { default = Vector3(1, 2, 3) },
                    target = { type = "GameObject" },
                }
                function Unit:OnUpdate()
                    self.health = self.health - 1
                    reachtest_seen = { self.label, self.fast, self.home.y, self.target and self.target:GetName() }
                end
                return Unit
            )");

            IO::ResourceUUID::Initialize(Math::UUID::GenerateNameBased(Math::UUID::ZERO, "LuaPluginReachTest"));
            IO::ResourceLoader::Instance().ClearCache();
            IO::ResourceLoader::Instance().Initialize(s_root);

            SceneManager::AddScene(Scene::Create("LuaPluginReachTest"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            _scene = SceneManager::GetCurScene();
            _object = GameObject::Create("Holder");
            _object->CreatePositionable();
            _scene->AddRootGameObject(_object);
            _probe = _object->AddComponent(ComponentRegistry::Instance().Create("n2luareach.Probe", *_object));
            _scene->ProcessAttachQueue();
        }

        void TearDown() override
        {
            n2luareach::g_script = nullptr;
            SceneManager::AddScene(Scene::Create("LuaPluginReachTest_Empty"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            Scripting::LuaRuntime::Instance().GetState()["reachtest_seen"] = sol::lua_nil;
            Scripting::LuaRuntime::Instance().GetState().collect_garbage();
            IO::ResourceLoader::Instance().ClearCache();
            std::error_code ec;
            fs::remove_all(s_root, ec);
        }

        void Run(const std::function<void(const n2::Object &)> &script)
        {
            bool ran = false;
            n2luareach::g_script = [&](const n2::Object &self)
            {
                try
                {
                    script(self);
                }
                catch (const n2::Error &error)
                {
                    ADD_FAILURE() << "refused: " << error.what();
                }
                ran = true;
            };
            _probe->OnUpdate();
            n2luareach::g_script = nullptr;
            EXPECT_TRUE(ran);
        }

        Scene *_scene = nullptr;
        GameObject::Ptr _object;
        Component *_probe = nullptr;
    };
}

TEST_F(LuaPluginReachTest, SpawnsAPrefabByItsPathAndItsUuid)
{
    const std::string uuid =
        IO::ResourceLoader::Instance().GetUUID(IO::ResourcePath("res://prefabs/enemy.prefab")).ToString();
    Run([&uuid](const n2::Object &self)
    {
        const n2::Object first = self.Spawn("res://prefabs/enemy.prefab");
        EXPECT_EQ(first.Name(), "Enemy");
        EXPECT_EQ(first.Position(), (n2::Vector3{1.0, 2.0, 3.0})) << "the prefab's own place";
        EXPECT_TRUE(first.FindChild("Eye"));
        EXPECT_FALSE(first.Parent());

        const n2::Object second = self.Spawn(uuid, {5.0, 6.0, 7.0}, {0.0, 2.0, 0.0, 0.0});
        EXPECT_NE(second, first);
        EXPECT_EQ(second.Position(), (n2::Vector3{5.0, 6.0, 7.0}));
        EXPECT_EQ(second.Rotation(), (n2::Quaternion{0.0, 1.0, 0.0, 0.0})) << "normalised";

        const n2::Object child = self.SpawnChild("res://prefabs/enemy.prefab");
        EXPECT_EQ(child.Parent(), self);

        EXPECT_EQ(CodeOf([&] { static_cast<void>(self.Spawn("res://prefabs/none.prefab")); }), N2_REFUSED);
        EXPECT_EQ(CodeOf([&] { static_cast<void>(self.Spawn("res://scripts/Unit.lua")); }), N2_REFUSED) << "no prefab";
        EXPECT_EQ(CodeOf([&] { static_cast<void>(self.Spawn("")); }), N2_REFUSED);
    });
    EXPECT_EQ(std::ranges::count_if(_scene->GetAllGameObjects(),
                                    [](const GameObject::Ptr &object) { return object->GetName() == "Enemy"; }),
              3);
}

TEST_F(LuaPluginReachTest, SpawnsAPrefabAsEntities)
{
    const std::size_t objects = _scene->GetAllGameObjects().size();
    Run([](const n2::Object &self)
    {
        const n2::EntityStore store(self);
        const n2::Entity first = store.Spawn("res://prefabs/enemy.prefab");
        EXPECT_EQ(store.Get<n2::Position>(first)->y, 2.0f) << "the prefab's own place";
        EXPECT_EQ(store.Count<>(), 2u) << "it and its eye";
        const std::vector<n2::Entity> more =
            store.SpawnMany(3, "res://prefabs/enemy.prefab", n2::Position{5.0f, 6.0f, 7.0f}, n2::Lifetime{});
        ASSERT_EQ(more.size(), 3u);
        EXPECT_EQ(store.Get<n2::Position>(more.back())->z, 7.0f);
        EXPECT_EQ(store.Count<n2::Lifetime>(), 3u) << "the roots";
        EXPECT_EQ(store.Count<n2::Parent>(), 4u) << "the eyes";
        EXPECT_EQ(CodeOf([&] { static_cast<void>(store.Spawn("res://prefabs/none.prefab")); }), N2_REFUSED);
        EXPECT_EQ(CodeOf([&] { static_cast<void>(store.Spawn("res://prefabs/enemy.prefab", n2::Parent{.entity = {9999, 9}})); }),
                  N2_GONE);
        EXPECT_EQ(store.Count<>(), 8u);
    });
    EXPECT_EQ(_scene->GetAllGameObjects().size(), objects);
}

TEST_F(LuaPluginReachTest, ReadsAndSetsAScriptsFieldsAsTheScriptHasThem)
{
    auto *script = _object->AddComponent<Scripting::LuaComponent>();
    script->SetScript(IO::ResourcePath("res://scripts/Unit.lua"));
    ASSERT_FALSE(script->HasMissingScript());
    _scene->ProcessAttachQueue();
    script->OnUpdate();

    Run([](const n2::Object &self)
    {
        const n2::ComponentRef unit = self.FindComponent("LuaComponent");
        ASSERT_TRUE(unit);
        EXPECT_EQ(unit.Get<double>("health"), 99.0) << "the live value, not the saved one";
        EXPECT_EQ(unit.Get<int>("health"), 99);
        EXPECT_EQ(unit.Get<std::string>("label"), "unit");
        EXPECT_FALSE(unit.Get<bool>("fast"));
        EXPECT_EQ(unit.Get<n2::Vector3>("home"), (n2::Vector3{1.0, 2.0, 3.0}));
        EXPECT_FALSE(unit.GetObjectField("target"));

        unit.Set("label", std::string("scout"));
        unit.Set("fast", true);
        unit.Set("home", n2::Vector3{0.0, 9.0, 0.0});
        unit.SetObjectField("target", self);
        EXPECT_EQ(unit.GetObjectField("target"), self);
        EXPECT_EQ(unit.Get<double>("health"), 99.0) << "the others are left alone";
        EXPECT_EQ(CodeOf([&] { static_cast<void>(unit.Get<double>("mana")); }), N2_NO_FIELD);
    });
    script->OnUpdate();
    // (asked first: making a sol::table of nil throws, and leaves the Lua stack uneven for the tests after this one)
    ASSERT_EQ(Scripting::LuaRuntime::Instance().GetState()["reachtest_seen"].get_type(), sol::type::table);
    sol::table seen = Scripting::LuaRuntime::Instance().GetState()["reachtest_seen"];
    EXPECT_EQ(seen.get<std::string>(1), "scout");
    EXPECT_TRUE(seen.get<bool>(2));
    EXPECT_FLOAT_EQ(seen.get<float>(3), 9.0f);
    EXPECT_EQ(seen.get<std::string>(4), "Holder");

    Run([](const n2::Object &self) { self.FindComponent("LuaComponent").SetObjectField("target", {}); });
    script->OnUpdate();
    seen = Scripting::LuaRuntime::Instance().GetState()["reachtest_seen"];
    EXPECT_TRUE(seen.get<sol::object>(4) == sol::lua_nil);
}

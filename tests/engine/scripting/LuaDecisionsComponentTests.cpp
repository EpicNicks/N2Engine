// Issue #563: StateMachine and BehaviourTree in a LuaComponent (docs/decisions.html): what replicates, and what the editor reads.
// The library itself: LuaDecisionsTests.cpp

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <math/UUID.hpp>
#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/serialization/FieldInfo.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace
{
    class LuaDecisionsComponentTest : public ::testing::Test
    {
    protected:
        static inline fs::path s_root;

        static void Write(const std::string &name, const std::string &source)
        {
            const fs::path path = s_root / "assets" / "decisions" / name;
            fs::create_directories(path.parent_path());
            std::ofstream(path) << source;
        }

        static void SetUpTestSuite()
        {
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
            s_root = fs::temp_directory_path() / "n2engine_lua_decisions_tests";
            std::error_code error;
            fs::remove_all(s_root, error);
            Write("Guard.lua", R"(
                local Guard = {}
                Guard.__index = Guard
                Guard.SerializableFields = { mind = { type = "string", default = "", replicated = true } }

                function Guard:OnAttach()
                    self.machine = StateMachine.New(self, {
                        initial = "patrol",
                        states = {
                            patrol = { go = { { to = "chase", after = 0.25 } } },
                            chase = { tree = { type = "sequence", "Reach", { type = "wait", seconds = 1 } } },
                        },
                    }, "mind")
                end
                function Guard:Reach() return true end
                function Guard:OnUpdate() self.machine:Update(0.125) end
                return Guard
            )");
            Write("Plain.lua", "local Plain = {} Plain.__index = Plain return Plain");
            Write("Broken.lua", R"(
                local Broken = {}
                Broken.__index = Broken
                function Broken:OnAttach() self.tree = BehaviourTree.New(self, { type = "sequnce", "Go" }) end
                return Broken
            )");
            IO::ResourceUUID::Initialize(Math::UUID::Random());
            IO::ResourceLoader::Instance().Initialize(s_root);
        }

        static void TearDownTestSuite()
        {
            std::error_code error;
            fs::remove_all(s_root, error);
        }

        static LuaComponent *Attach(const GameObject::Ptr &object, const std::string &script)
        {
            auto *component = object->AddComponent<LuaComponent>();
            component->SetScript(IO::ResourcePath("res://decisions/" + script));
            component->OnAttach();
            return component;
        }

        static json Mind(LuaComponent &component)
        {
            std::vector<FieldInfo> replicated;
            for (const FieldInfo &field : component.DescribeFields())
            {
                if (field.replicated)
                {
                    replicated.push_back(field);
                }
            }
            return component.SerializeReplicated(replicated).at("scriptData").at("mind");
        }
    };
}

TEST_F(LuaDecisionsComponentTest, TheStateIsInTheReplicatedField)
{
    const auto object = GameObject::Create("Guard");
    LuaComponent *const guard = Attach(object, "Guard.lua");
    ASSERT_FALSE(guard->HasMissingScript());
    EXPECT_EQ(Mind(*guard), "");
    guard->OnUpdate();
    EXPECT_EQ(Mind(*guard), "patrol@0");
    guard->OnUpdate();
    EXPECT_EQ(Mind(*guard), "patrol@125000");
    guard->OnUpdate();
    const json chasing = Mind(*guard);
    EXPECT_EQ(chasing, "chase@0{125000;1=2,3=125000}");
    guard->OnUpdate();
    const json after = Mind(*guard);

    // Another object with that value goes on from there, as one that a rollback puts back does
    const auto other = GameObject::Create("Other");
    LuaComponent *const twin = Attach(other, "Guard.lua");
    twin->SetField<std::string>("mind", chasing.get<std::string>());
    twin->OnUpdate();
    EXPECT_EQ(Mind(*twin), after);
    EXPECT_FALSE(guard->IsFaulted());
}

TEST_F(LuaDecisionsComponentTest, TheEditorReadsWhatRuns)
{
    const auto object = GameObject::Create("Guard");
    LuaComponent *const guard = Attach(object, "Guard.lua");
    json all = guard->DescribeDecisions();
    ASSERT_EQ(all.size(), 1u) << all;
    EXPECT_EQ(all[0].at("kind"), "stateMachine");
    EXPECT_EQ(all[0].at("field"), "mind");
    EXPECT_FALSE(all[0].contains("state")) << "before the first Update";

    for (int i = 0; i < 3; ++i)
    {
        guard->OnUpdate();
    }
    all = guard->DescribeDecisions();
    EXPECT_EQ(all[0].at("state"), "chase");
    const json &states = all[0].at("states");
    ASSERT_EQ(states.size(), 2u);
    EXPECT_EQ(states[0].at("name"), "chase");
    EXPECT_EQ(states[0].at("active"), true);
    EXPECT_FALSE(states[0].contains("go"));
    EXPECT_EQ(states[1].at("go"), json::array({"chase"}));
    const json &nodes = states[0].at("inner").at("nodes");
    ASSERT_EQ(nodes.size(), 3u);
    EXPECT_EQ(nodes[0], (json{{"type", "sequence"}, {"parent", 0}, {"status", "running"}}));
    EXPECT_EQ(nodes[1], (json{{"type", "run"}, {"name", "Reach"}, {"parent", 1}, {"status", "success"}}));
    EXPECT_EQ(nodes[2], (json{{"type", "wait"}, {"parent", 1}, {"status", "running"}}));
}

TEST_F(LuaDecisionsComponentTest, AScriptWithoutOneHasAnEmptyList)
{
    const auto object = GameObject::Create("Plain");
    EXPECT_EQ(Attach(object, "Plain.lua")->DescribeDecisions(), json::array());
    const auto bare = GameObject::Create("Bare");
    EXPECT_EQ(bare->AddComponent<LuaComponent>()->DescribeDecisions(), json::array());
    // A definition that is wrong is an error of the script's function, and nothing is made
    const auto broken = GameObject::Create("Broken");
    LuaComponent *const component = Attach(broken, "Broken.lua");
    EXPECT_EQ(component->DescribeDecisions(), json::array());
    EXPECT_FALSE(component->IsFaulted());
}

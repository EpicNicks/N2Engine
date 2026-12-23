// Scripts and native plugin components (issue #480 stage P7c; docs/scripting-lua.html#native-fields): GetComponent and
// GetComponents with a plugin's type name, fields read and written as members, writes checked and clamped as the
// editor's are, errors, and references that outlive their component. The plugins are the sample (linked in:
// NativePluginSampleStatic.cpp) and one written here with the kinds the sample lacks. A loaded plugin stays loaded.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/GameObjectScene.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
using nlohmann::json;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;
using Scripting::LuaRuntime;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    /// "p7luakinds.Shape": a Vector2, a Vector4 and a Quaternion, which the sample's components do not have
    int Kinds(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p7luakinds";
        info->version = "1";
        n2_field fields[4];
        std::memset(fields, 0, sizeof(fields));
        fields[3].name = "count";
        fields[3].kind = N2_FIELD_INT;
        fields[3].flags = N2_FIELD_RANGE;
        fields[3].minimum = 0.0;
        fields[3].maximum = 10.0;
        fields[0].name = "flat";
        fields[0].kind = N2_FIELD_VECTOR2;
        fields[1].name = "four";
        fields[1].kind = N2_FIELD_VECTOR4;
        fields[2].name = "turn";
        fields[2].kind = N2_FIELD_QUATERNION;
        n2_component shape{};
        shape.struct_size = sizeof(n2_component);
        shape.field_size = sizeof(n2_field);
        shape.name = "Shape";
        shape.fields = fields;
        shape.field_count = 4;
        return host->register_component(host->context, &shape);
    }

    void Load(const char *name, const n2_plugin_init_function init)
    {
        if (PluginRegistry::Instance().Find(name) == nullptr)
        {
            const auto loaded = PluginRegistry::Instance().Register(init, name);
            ASSERT_TRUE(loaded.has_value()) << loaded.error();
        }
    }

    PluginComponent *Add(GameObject &object, const std::string &typeName)
    {
        auto *added = object.AddComponent(ComponentRegistry::Instance().Create(typeName, object));
        return dynamic_cast<PluginComponent *>(added);
    }

    /// Runs a chunk that returns a string: "" when everything it checked held, else what did not
    std::string RunLua(const std::string &source)
    {
        const sol::protected_function_result result = LuaRuntime::Instance().RunChunk(source, "plugin-fields-test");
        if (!result.valid())
        {
            return "error: " + LuaRuntime::ErrorText(result);
        }
        return result.get<std::string>();
    }

    class LuaPluginComponentTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            ASSERT_TRUE(LuaRuntime::Instance().Initialize());
            Load("n2sample", &n2_plugin_init_n2sample);
            Load("p7luakinds", &Kinds);
        }

        Scene *_scene = nullptr;
        GameObject::Ptr _object;
        PluginComponent *_spinner = nullptr;

        void SetUp() override
        {
            SceneManager::AddScene(Scene::Create("LuaPluginComponents"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            _scene = SceneManager::GetCurScene();
            _object = GameObject::Create("Spun");
            _spinner = Add(*_object, "n2sample.Spinner");
            _scene->AddRootGameObject(_object);
        }

        void TearDown() override
        {
            _object.reset();
            SceneManager::AddScene(Scene::Create("LuaPluginComponents_Teardown"), true);
            SceneManager::ProcessAnyPendingSceneChange();
        }
    };

    constexpr const char *kFind = R"(
        local object = SceneManager.GetCurrentScene():FindGameObject("Spun")
        local spinner = object:GetComponent("n2sample.Spinner")
    )";
}

TEST_F(LuaPluginComponentTest, AScriptReadsEveryKindOfField)
{
    ASSERT_NE(_spinner, nullptr);
    _spinner->SetEditorFields({{"angle", 12.5}, {"direction", "Backward"}, {"label", "hello"},
                               {"tint", {{"r", 0.25}, {"g", 0.5}, {"b", 0.75}, {"a", 1.0}}}},
                              nullptr);
    EXPECT_EQ(RunLua(std::string(kFind) + R"(
        if spinner == nil then return "no Spinner" end
        if spinner:GetTypeName() ~= "n2sample.Spinner" then return "type " .. spinner:GetTypeName() end
        if spinner.angle ~= 12.5 then return "angle " .. tostring(spinner.angle) end
        if spinner.speed ~= 90 then return "speed " .. tostring(spinner.speed) end
        if math.type(spinner.turns) ~= "integer" then return "turns is not an integer" end
        if spinner.running ~= true then return "running" end
        if spinner.direction ~= "Backward" then return "direction " .. tostring(spinner.direction) end
        if spinner.label ~= "hello" then return "label" end
        if spinner.axis.y ~= 1 or spinner.axis.x ~= 0 then return "axis" end
        local tint = spinner.tint
        if tint.r ~= 0.25 or tint.g ~= 0.5 or tint.b ~= 0.75 or tint.a ~= 1 then return "tint" end
        if spinner:GetField("speed") ~= 90 then return "GetField" end
        local names = spinner:GetFieldNames()
        if names[1] ~= "speed" or #names ~= 9 then return "field names" end
        if not spinner:IsValid() or spinner:GetGameObject() ~= object then return "the reference" end
        return ""
    )"),
              "");
}

TEST_F(LuaPluginComponentTest, AScriptsWriteIsClampedAndCheckedAsTheEditorsIs)
{
    // What the editor makes of the same writes
    const GameObject::Ptr edited = GameObject::Create("Edited");
    PluginComponent *byEditor = Add(*edited, "n2sample.Spinner");
    byEditor->SetEditorFields({{"speed", 3600.0}, {"angle", 7.0}, {"running", false},
                               {"direction", "Backward"}, {"label", "set by a script"},
                               {"axis", {{"x", 1.0}, {"y", 0.0}, {"z", 0.0}}},
                               {"tint", {{"r", 1.0}, {"g", 0.0}, {"b", 0.0}, {"a", 0.5}}}},
                              nullptr);
    EXPECT_EQ(RunLua(std::string(kFind) + R"(
        spinner.speed = 5000          -- the range is 0 to 3600
        if spinner.speed ~= 3600 then return "not clamped: " .. tostring(spinner.speed) end
        spinner.angle = 7
        spinner.running = false
        spinner.direction = "Backward"
        spinner:SetField("label", "set by a script")
        spinner.axis = Vector3(1, 0, 0)
        spinner.tint = Color.new(1, 0, 0, 0.5)
        return ""
    )"),
              "");
    const json saved = _spinner->Serialize();
    const json expected = byEditor->Serialize();
    for (const char *field : {"speed", "angle", "running", "direction", "label", "axis", "tint"})
    {
        EXPECT_EQ(saved.at(field), expected.at(field)) << field;
    }

    // Refusals are errors that say why, and change nothing
    const auto refused = [this](const std::string &statement, const std::string &expected)
    {
        const std::string result = RunLua(std::string(kFind) + statement + "\nreturn ''");
        EXPECT_NE(result.find(expected), std::string::npos) << statement << " gave: " << result;
    };
    refused("spinner.label = string.rep('x', 40)", "at most 32 bytes");
    refused("spinner.direction = 'Sideways'", "Field 'direction': 'Sideways' is not one of Forward, Backward");
    refused("spinner.turns = 3", "Field 'turns' is read-only");
    refused("spinner.speed = 'fast'", "n2sample.Spinner.speed takes a number, not a string");

    refused("spinner.axis = 3", "takes a Vector3");
    refused("spinner.nothing = 1", "n2sample.Spinner has no field 'nothing'. Its fields: speed, angle, turns");
    refused("local x = spinner.nothing", "has no field 'nothing'");
    EXPECT_EQ(_spinner->Serialize().at("label"), "set by a script");
    EXPECT_EQ(_spinner->Serialize().at("direction"), "Backward");
    EXPECT_EQ(_spinner->Serialize().at("turns"), 0);
}

TEST_F(LuaPluginComponentTest, VectorsOfFourAndQuaternionsKeepTheirComponents)
{
    Add(*_object, "p7luakinds.Shape");
    EXPECT_EQ(RunLua(R"(
        local object = SceneManager.GetCurrentScene():FindGameObject("Spun")
        local shape = object:GetComponent("p7luakinds.Shape")
        shape.flat = Vector2(1, 2)
        shape.four = Vector4(4, 1, 2, 3)  -- w, x, y, z
        shape.turn = Quaternion(0, 1, 0, 0)   -- w, x, y, z: half a turn about x
        shape.count = 4.0                    -- a whole float is an integer
        if math.type(shape.count) ~= "integer" or shape.count ~= 4 then return "count" end
        shape.count = 50                     -- the range is 0 to 10
        if shape.count ~= 10 then return "count not clamped" end
        local ok, message = pcall(function() shape.count = 1.5 end)
        if ok or not string.find(message, "takes an integer", 1, true) then return "1.5: " .. tostring(message) end
        local f, v, q = shape.flat, shape.four, shape.turn
        if f.x ~= 1 or f.y ~= 2 then return "flat" end
        if v.w ~= 4 or v.x ~= 1 or v.y ~= 2 or v.z ~= 3 then return "four" end
        if q.w ~= 0 or q.x ~= 1 then return "turn" end
        return ""
    )"),
              "");
    const json saved = dynamic_cast<PluginComponent *>(_object->GetAllComponents().back().get())->Serialize();
    EXPECT_EQ(saved.at("four"), (json{{"x", 1.0}, {"y", 2.0}, {"z", 3.0}, {"w", 4.0}}));
    EXPECT_EQ(saved.at("turn"), (json{{"x", 1.0}, {"y", 0.0}, {"z", 0.0}, {"w", 0.0}}));
    EXPECT_EQ(saved.at("count"), 10);
}

TEST_F(LuaPluginComponentTest, GetComponentsListsThemAndAbsentOrMissingOnesAreNil)
{
    Add(*_object, "n2sample.Spinner");
    _object->AddComponent(ComponentRegistry::Instance().CreateForData("p7luaabsent.Thing", *_object));
    EXPECT_EQ(RunLua(std::string(kFind) + R"(
        local all = object:GetComponents("n2sample.Spinner")
        if #all ~= 2 then return "GetComponents gave " .. #all end
        if all[1] ~= spinner or all[2] == spinner then return "identity" end
        if object:GetComponent("n2sample.Mover") ~= nil then return "an absent one" end
        if object:GetComponent("p7luaabsent.Thing") ~= nil then return "a missing plugin's" end
        if #object:GetComponents("p7luaabsent.Thing") ~= 0 then return "a missing plugin's, listed" end
        return ""
    )"),
              "");
}

TEST_F(LuaPluginComponentTest, AddComponentAddsOneAndSaysWhyItCannot)
{
    EXPECT_EQ(RunLua(std::string(kFind) + R"(
        local mover = object:AddComponent("n2sample.Mover")
        if object:GetComponent("n2sample.Mover") ~= mover then return "not there" end
        mover.speed = 2
        if mover.speed ~= 2 then return "its field" end
        local ok, message = pcall(function() object:AddComponent("p7luaabsent.Thing") end)
        if ok or not string.find(message, "is its native plugin loaded?", 1, true) then
            return "AddComponent: " .. tostring(message)
        end
        return ""
    )"),
              "");
    _scene->ProcessAttachQueue();
    EXPECT_EQ(_object->GetComponentCount(), 2u);
}

TEST_F(LuaPluginComponentTest, AReferenceOutlivesItsComponentAsAnEngineComponentsDoes)
{
    ASSERT_EQ(RunLua(std::string(kFind) + R"(
        kept = spinner
        return ""
    )"),
              "");
    ASSERT_TRUE(_object->RemoveComponent(_spinner));
    EXPECT_EQ(RunLua(R"(
        if kept:IsValid() then return "still valid" end
        local ok, message = pcall(function() return kept.angle end)
        if ok or not string.find(message, "destroyed PluginComponent", 1, true) then
            return "read: " .. tostring(message)
        end
        ok = pcall(function() kept.angle = 1 end)
        if ok then return "written" end
        kept = nil
        return ""
    )"),
              "");
}

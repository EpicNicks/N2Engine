// Fields of other plugin components through the world table (issue #480 stage P7c; docs/scripting-lua.html#native-fields):
// find_component, get_field and set_field. A second plugin, written here, reads and writes the sample's Spinner (linked
// in: NativePluginSampleStatic.cpp). Its writes are checked and clamped as the editor's are. A loaded plugin stays
// loaded, so every test copes with running after any other.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/GameObjectScene.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
using nlohmann::json;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    // ----- the plugin "p7fields": a component "Reader" whose update runs the test's script -----

    std::function<void(const n2_component_call &)> g_script;
    const n2_host *g_fieldsHost = nullptr;

    int ReaderUpdate(void *, const n2_component_call *call, char *, std::uint32_t)
    {
        if (g_script)
        {
            g_script(*call);
        }
        return 0;
    }

    int Fields(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        g_fieldsHost = host;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p7fields";
        info->version = "1";
        n2_field own{};
        own.name = "own";
        own.kind = N2_FIELD_INT;
        n2_component reader{};
        reader.struct_size = sizeof(n2_component);
        reader.field_size = sizeof(n2_field);
        reader.name = "Reader";
        reader.fields = &own;
        reader.field_count = 1;
        reader.on_update = &ReaderUpdate;
        return host->register_component(host->context, &reader);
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

    /// Runs `script` as the Reader's update, once
    void RunOnce(PluginComponent &reader, std::function<void(const n2_component_call &)> script)
    {
        g_script = std::move(script);
        reader.OnUpdate();
        g_script = nullptr;
    }

    n2_field_value Number(const double value)
    {
        n2_field_value result{};
        result.number[0] = value;
        return result;
    }

    n2_field_value Integer(const std::int64_t value)
    {
        n2_field_value result{};
        result.integer = value;
        return result;
    }

    n2_field_value Text(const char *text)
    {
        n2_field_value result{};
        result.text.data = const_cast<char *>(text);
        result.text.length = static_cast<std::uint32_t>(std::strlen(text));
        return result;
    }

    class PluginFieldTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            Load("p7fields", &Fields);
            Load("n2sample", &n2_plugin_init_n2sample);
        }

        void TearDown() override { g_script = nullptr; }
    };
}

TEST_F(PluginFieldTest, AnotherPluginReadsTheSamplesFieldsByTheirKinds)
{
    ASSERT_NE(g_fieldsHost, nullptr);
    EXPECT_EQ(g_fieldsHost->engine_features & N2_FEATURE_FIELDS, N2_FEATURE_FIELDS);

    const GameObject::Ptr object = GameObject::Create("Both");
    PluginComponent *spinner = Add(*object, "n2sample.Spinner");
    PluginComponent *reader = Add(*object, "p7fields.Reader");
    ASSERT_NE(spinner, nullptr);
    ASSERT_NE(reader, nullptr);
    spinner->SetEditorFields({{"angle", 45.5}, {"direction", "Backward"}, {"label", "turning"}}, nullptr);
    reader->OnAttach();

    RunOnce(*reader, [](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        void *const context = world.context;
        EXPECT_GE(world.struct_size, offsetof(n2_world, set_field) + sizeof(world.set_field));
        n2_component_handle found = 0;
        ASSERT_EQ(world.find_component(context, call.self, "n2sample.Spinner", &found), N2_OK);
        ASSERT_NE(found, 0u);
        n2_component_handle again = 0;
        world.find_component(context, call.self, "n2sample.Spinner", &again);
        EXPECT_EQ(again, found) << "one handle per component";

        std::uint32_t kind = 0;
        n2_field_value value{};
        EXPECT_EQ(world.get_field(context, found, "angle", &kind, &value), N2_OK);
        EXPECT_EQ(kind, N2_FIELD_FLOAT);
        EXPECT_EQ(value.number[0], 45.5);
        EXPECT_EQ(world.get_field(context, found, "direction", &kind, &value), N2_OK);
        EXPECT_EQ(kind, N2_FIELD_ENUM);
        EXPECT_EQ(value.integer, 1);
        EXPECT_EQ(world.get_field(context, found, "running", nullptr, &value), N2_OK);
        EXPECT_EQ(value.integer, 1);
        EXPECT_EQ(world.get_field(context, found, "axis", &kind, &value), N2_OK);
        EXPECT_EQ(kind, N2_FIELD_VECTOR3);
        EXPECT_EQ(value.number[1], 1.0);

        // A string into the caller's room: the length first, then the text, cut to the room given
        n2_field_value text{};
        EXPECT_EQ(world.get_field(context, found, "label", &kind, &text), N2_OK);
        EXPECT_EQ(kind, N2_FIELD_STRING);
        EXPECT_EQ(text.text.length, 7u);
        char room[4] = {'x', 'x', 'x', 'x'};
        text.text.data = room;
        text.text.capacity = 4;
        EXPECT_EQ(world.get_field(context, found, "label", nullptr, &text), N2_OK);
        EXPECT_EQ(std::string(room, 4), "turn");
        EXPECT_EQ(text.text.length, 7u) << "the whole length: it was cut";
        text.text.data = nullptr;
        EXPECT_EQ(world.get_field(context, found, "label", nullptr, &text), N2_BAD_VALUE);

        EXPECT_EQ(world.get_field(context, found, "nothing", &kind, &value), N2_NO_FIELD);
        EXPECT_EQ(world.get_field(context, found, "angle", &kind, nullptr), N2_BAD_VALUE);
    });
    reader->OnDestroy();
}

TEST_F(PluginFieldTest, AWriteIsCheckedAndClampedAsTheEditorsIs)
{
    const GameObject::Ptr object = GameObject::Create("Both");
    PluginComponent *spinner = Add(*object, "n2sample.Spinner");
    PluginComponent *reader = Add(*object, "p7fields.Reader");
    // What the editor makes of the same values
    const GameObject::Ptr edited = GameObject::Create("Edited");
    PluginComponent *byEditor = Add(*edited, "n2sample.Spinner");
    byEditor->SetEditorFields({{"speed", 3600.0}, {"label", "set"}, {"direction", "Backward"}}, nullptr);
    reader->OnAttach();

    RunOnce(*reader, [](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        void *const context = world.context;
        n2_component_handle spinner = 0;
        ASSERT_EQ(world.find_component(context, call.self, "n2sample.Spinner", &spinner), N2_OK);
        const n2_field_value tooFast = Number(5000.0); // the range is 0 to 3600
        EXPECT_EQ(world.set_field(context, spinner, "speed", &tooFast), N2_OK);
        n2_field_value read{};
        world.get_field(context, spinner, "speed", nullptr, &read);
        EXPECT_EQ(read.number[0], 3600.0) << "clamped, and seen at once";
        const n2_field_value label = Text("set");
        EXPECT_EQ(world.set_field(context, spinner, "label", &label), N2_OK);
        const n2_field_value backward = Integer(1);
        EXPECT_EQ(world.set_field(context, spinner, "direction", &backward), N2_OK);

        // Refused, setting nothing
        const n2_field_value nan = Number(std::numeric_limits<double>::quiet_NaN());
        const n2_field_value noSuchOption = Integer(2);
        const n2_field_value tooLong = Text("a label longer than its thirty-two bytes");
        EXPECT_EQ(world.set_field(context, spinner, "angle", &nan), N2_BAD_VALUE);
        EXPECT_EQ(world.set_field(context, spinner, "direction", &noSuchOption), N2_BAD_VALUE);
        EXPECT_EQ(world.set_field(context, spinner, "label", &tooLong), N2_BAD_VALUE);
        EXPECT_EQ(world.set_field(context, spinner, "nothing", &tooFast), N2_NO_FIELD);
        const n2_field_value three = Integer(3);
        EXPECT_EQ(world.set_field(context, spinner, "turns", &three), N2_BAD_VALUE) << "read-only, as in the editor";
        EXPECT_EQ(world.set_field(context, spinner, "speed", nullptr), N2_BAD_VALUE);
    });
    const json saved = spinner->Serialize();
    const json expected = byEditor->Serialize();
    for (const char *field : {"speed", "label", "direction", "angle", "turns"})
    {
        EXPECT_EQ(saved.at(field), expected.at(field)) << field;
    }
    reader->OnDestroy();
}

TEST_F(PluginFieldTest, TheCallingComponentIsNotSetThroughTheTable)
{
    const GameObject::Ptr object = GameObject::Create("Self");
    PluginComponent *reader = Add(*object, "p7fields.Reader");
    reader->SetEditorFields({{"own", 4}}, nullptr);
    reader->OnAttach();
    RunOnce(*reader, [](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        n2_component_handle self = 0;
        ASSERT_EQ(world.find_component(world.context, call.self, "p7fields.Reader", &self), N2_OK);
        ASSERT_NE(self, 0u);
        const n2_field_value seven = Integer(7);
        EXPECT_EQ(world.set_field(world.context, self, "own", &seven), N2_NOT_NOW);
        call.fields[0].integer = 9; // the way to change its own
        n2_field_value read{};
        EXPECT_EQ(world.get_field(world.context, self, "own", nullptr, &read), N2_OK);
        EXPECT_EQ(read.integer, 4) << "the value when the callback began";
    });
    EXPECT_EQ(reader->Serialize().at("own"), 9);
    reader->OnDestroy();
}

TEST_F(PluginFieldTest, AnAbsentTypeAMissingPluginAndAGoneComponentAreNotReached)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-fields-gone");
    const GameObject::Ptr object = GameObject::Create("Holder");
    scene->AddRootGameObject(object);
    PluginComponent *reader = Add(*object, "p7fields.Reader");
    PluginComponent *spinner = Add(*object, "n2sample.Spinner");
    object->AddComponent(ComponentRegistry::Instance().CreateForData("p7absent.Thing", *object));
    reader->OnAttach();

    n2_component_handle kept = 0;
    RunOnce(*reader, [&kept](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        n2_component_handle found = 99;
        EXPECT_EQ(world.find_component(world.context, call.self, "p7absent.Thing", &found), N2_OK);
        EXPECT_EQ(found, 0u) << "a missing plugin's component";
        found = 99;
        EXPECT_EQ(world.find_component(world.context, call.self, "Transform", &found), N2_OK);
        EXPECT_EQ(found, 0u) << "no component type: a transform is reached through the object";
        EXPECT_EQ(world.find_component(world.context, call.self, nullptr, &found), N2_BAD_VALUE);
        world.find_component(world.context, call.self, "n2sample.Spinner", &kept);
    });
    ASSERT_NE(kept, 0u);
    ASSERT_TRUE(object->RemoveComponent(spinner));
    RunOnce(*reader, [kept](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        n2_field_value value{};
        const n2_field_value one = Integer(1);
        EXPECT_EQ(world.get_field(world.context, kept, "angle", nullptr, &value), N2_GONE);
        EXPECT_EQ(world.set_field(world.context, kept, "angle", &one), N2_GONE);
        EXPECT_EQ(world.get_field(world.context, call.self, "own", nullptr, &value), N2_GONE)
            << "an object's handle names no component";
        n2_component_handle found = 99;
        EXPECT_EQ(world.find_component(world.context, call.self, "n2sample.Spinner", &found), N2_OK);
        EXPECT_EQ(found, 0u);
    });
    reader->OnDestroy();
}

// Native plugin components (issue #480 stage P4; docs/scripting-lua.html#native-components): registration, the saved
// form, the inspector's fields, the lifecycle callbacks, a missing plugin and the registry hash. The plugins are the
// sample (linked in: NativePluginSampleStatic.cpp) and ones written here, so these run on every platform. A loaded
// plugin stays loaded, so every test copes with running after any other.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <math/UUID.hpp>
#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Time.hpp"
#include "engine/network/NetworkFingerprint.hpp"
#include "engine/network/NetworkHash.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/prefabs/PrefabNesting.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/ReferenceResolver.hpp"

using namespace N2Engine;
using nlohmann::json;
using Plugins::Plugin;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    // ----- the plugin "p4kinds": a field of every kind, and callbacks that say what ran -----

    enum ProbeField
    {
        kFlag,
        kCount,
        kRatio,
        kName,
        kTwo,
        kThree,
        kFour,
        kTurn,
        kTint,
        kMode,
        kProbeFieldCount
    };

    enum class Behaviour
    {
        Change, // update adds to count and two.x and renames
        Fail,   // writes, then reports an error
        Bad,    // writes values the fields cannot take, and one they can
        Idle,
    };

    std::vector<std::string> g_events;
    Behaviour g_behaviour = Behaviour::Change;
    double g_delta = -1.0;
    int g_userTag = 0;
    bool g_userSeen = true;

    int Record(const char *what, const n2_component_call *call)
    {
        g_events.emplace_back(what);
        g_userSeen = g_userSeen && call->user == &g_userTag && call->field_count == kProbeFieldCount &&
                     call->struct_size >= sizeof(n2_component_call);
        g_delta = call->delta_time;
        return 0;
    }

    void *ProbeCreate(void *user)
    {
        g_userSeen = g_userSeen && user == &g_userTag;
        g_events.emplace_back("create");
        return new int(41);
    }

    void ProbeFree(void *instance, void *)
    {
        g_events.emplace_back("free");
        delete static_cast<int *>(instance);
    }

    int ProbeAttach(void *instance, const n2_component_call *call, char *, std::uint32_t)
    {
        g_userSeen = g_userSeen && instance != nullptr && *static_cast<int *>(instance) == 41;
        return Record("attach", call);
    }

    int ProbeEnable(void *, const n2_component_call *call, char *, std::uint32_t) { return Record("enable", call); }
    int ProbeDisable(void *, const n2_component_call *call, char *, std::uint32_t) { return Record("disable", call); }
    int ProbeDestroy(void *, const n2_component_call *call, char *, std::uint32_t) { return Record("destroy", call); }
    int ProbeFixed(void *, const n2_component_call *call, char *, std::uint32_t) { return Record("fixed", call); }
    int ProbeLate(void *, const n2_component_call *call, char *, std::uint32_t) { return Record("late", call); }

    int ProbeUpdate(void *, const n2_component_call *call, char *error, std::uint32_t capacity)
    {
        Record("update", call);
        n2_field_value *fields = call->fields;
        switch (g_behaviour)
        {
        case Behaviour::Change:
        {
            fields[kCount].integer += 1;
            fields[kTwo].number[0] += 1.0;
            n2_text &name = fields[kName].text;
            if (name.capacity >= 3)
            {
                std::memcpy(name.data, "upd", 3);
                name.length = 3;
            }
            return 0;
        }
        case Behaviour::Fail:
            fields[kCount].integer = 9;
            std::snprintf(error, capacity, "told to");
            return 1;
        case Behaviour::Bad:
            fields[kRatio].number[0] = std::numeric_limits<double>::quiet_NaN();
            fields[kMode].integer = 7;
            fields[kName].text.length = 100;
            std::memset(fields[kTurn].number, 0, sizeof(fields[kTurn].number));
            fields[kThree].number[0] = 1e300; // beyond a float
            fields[kCount].integer = 5;
            return 0;
        case Behaviour::Idle:
            return 0;
        }
        return 0;
    }

    void Describe(n2_field &field, const char *name, const std::uint32_t kind, const std::uint32_t flags = 0)
    {
        std::memset(&field, 0, sizeof(field));
        field.name = name;
        field.kind = kind;
        field.flags = flags;
    }

    const char *const kModes[] = {"Off", "On", "Auto"};
    char g_defaultName[] = "abc";

    /// The description of "Probe", for the loaded plugin and for the broken copies of it
    struct Description
    {
        std::vector<n2_field> fields = std::vector<n2_field>(kProbeFieldCount);
        n2_component component{};

        Description()
        {
            Describe(fields[kFlag], "flag", N2_FIELD_BOOL);
            fields[kFlag].default_value.integer = 1;
            Describe(fields[kCount], "count", N2_FIELD_INT, N2_FIELD_RANGE | N2_FIELD_REPLICATED);
            fields[kCount].default_value.integer = 3;
            fields[kCount].minimum = -10.0;
            fields[kCount].maximum = 10.0;
            Describe(fields[kRatio], "ratio", N2_FIELD_FLOAT);
            fields[kRatio].default_value.number[0] = 0.5;
            fields[kRatio].tooltip = "a ratio";
            Describe(fields[kName], "name", N2_FIELD_STRING);
            fields[kName].default_value.text = {g_defaultName, 3, 8};
            Describe(fields[kTwo], "two", N2_FIELD_VECTOR2);
            fields[kTwo].default_value.number[0] = 1.0;
            fields[kTwo].default_value.number[1] = 2.0;
            Describe(fields[kThree], "three", N2_FIELD_VECTOR3, N2_FIELD_HIDDEN);
            Describe(fields[kFour], "four", N2_FIELD_VECTOR4);
            Describe(fields[kTurn], "turn", N2_FIELD_QUATERNION);
            Describe(fields[kTint], "tint", N2_FIELD_COLOR);
            Describe(fields[kMode], "mode", N2_FIELD_ENUM);
            fields[kMode].options = kModes;
            fields[kMode].option_count = 3;
            fields[kMode].default_value.integer = 1;

            component.struct_size = sizeof(n2_component);
            component.field_size = sizeof(n2_field);
            component.name = "Probe";
            component.fields = fields.data();
            component.field_count = kProbeFieldCount;
            component.user = &g_userTag;
            component.create_instance = &ProbeCreate;
            component.free_instance = &ProbeFree;
            component.on_attach = &ProbeAttach;
            component.on_enable = &ProbeEnable;
            component.on_update = &ProbeUpdate;
            component.on_fixed_update = &ProbeFixed;
            component.on_late_update = &ProbeLate;
            component.on_disable = &ProbeDisable;
            component.on_destroy = &ProbeDestroy;
        }
    };

    void *NoInstance(void *) { return nullptr; }

    int NeverRuns(void *, const n2_component_call *, char *, std::uint32_t)
    {
        g_events.emplace_back("ran without an instance");
        return 0;
    }

    const n2_host *g_kindsHost = nullptr;

    int Kinds(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        g_kindsHost = host;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4kinds";
        info->version = "1";
        // On this stack: the host copies a description before it returns
        Description probe;
        if (host->register_component(host->context, &probe.component) != 0)
        {
            return 1;
        }
        n2_component only{};
        only.struct_size = sizeof(n2_component);
        only.name = "Only";
        only.flags = N2_COMPONENT_SINGLETON;
        n2_component broken{};
        broken.struct_size = sizeof(n2_component);
        broken.name = "NoInstance";
        broken.create_instance = &NoInstance;
        broken.on_attach = &NeverRuns;
        broken.on_update = &NeverRuns;
        broken.on_destroy = &NeverRuns;
        return host->register_component(host->context, &only) + host->register_component(host->context, &broken);
    }

    std::function<int(const n2_host *, Description &)> g_break;

    int Broken(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4broken";
        Description description;
        (void)g_break(host, description); // a refusal fails the load even when the plugin ignores it
        return 0;
    }

    /// A description a plugin built against a newer header would give: both structs with a member more
    struct LongerField
    {
        n2_field field;
        std::uint64_t later;
    };

    int Stride(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4stride";
        LongerField fields[2]{};
        Describe(fields[0].field, "first", N2_FIELD_INT);
        fields[0].field.default_value.integer = 1;
        fields[0].later = ~0ull;
        Describe(fields[1].field, "second", N2_FIELD_INT);
        fields[1].field.default_value.integer = 2;
        struct
        {
            n2_component component;
            std::uint64_t later;
        } longer{};
        longer.component.struct_size = sizeof(longer);
        longer.component.field_size = sizeof(LongerField);
        longer.component.name = "Two";
        longer.component.fields = &fields[0].field;
        longer.component.field_count = 2;
        return host->register_component(host->context, &longer.component);
    }

    void Load(const char *name, const n2_plugin_init_function init)
    {
        if (PluginRegistry::Instance().Find(name) == nullptr)
        {
            const auto loaded = PluginRegistry::Instance().Register(init, name);
            ASSERT_TRUE(loaded.has_value()) << loaded.error();
        }
    }

    // ----- helpers -----

    constexpr const char *kObjectId = "00000000-0000-4000-8000-000000000001";
    constexpr const char *kComponentId = "00000000-0000-4000-8000-000000000002";

    PluginComponent *Add(GameObject &object, const std::string &typeName)
    {
        auto *added = object.AddComponent(ComponentRegistry::Instance().Create(typeName, object));
        return dynamic_cast<PluginComponent *>(added);
    }

    json ObjectWith(const std::string &typeName, const json &data)
    {
        return {{"uuid", kObjectId},
                {"name", "Holder"},
                {"components", json::array({json{{"type", typeName}, {"data", data}}})},
                {"children", json::array()}};
    }

    PluginComponent *FirstPluginComponent(const GameObject &object)
    {
        return object.GetAllComponents().empty()
                   ? nullptr
                   : dynamic_cast<PluginComponent *>(object.GetAllComponents().front().get());
    }

    const FieldInfo *FieldNamed(const std::vector<FieldInfo> &fields, const std::string &name)
    {
        const auto found = std::ranges::find(fields, name, &FieldInfo::name);
        return found == fields.end() ? nullptr : &*found;
    }

    class PluginComponentTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            Load("p4kinds", &Kinds);
            Load("n2sample", &n2_plugin_init_n2sample);
        }

        void SetUp() override
        {
            g_events.clear();
            g_behaviour = Behaviour::Change;
            g_userSeen = true;
        }
    };
}

// ---------------------------------------------------------------------------------------------------------------------
// Registration

TEST_F(PluginComponentTest, ALoadedPluginsComponentsAreRegisteredTypes)
{
    ComponentRegistry &registry = ComponentRegistry::Instance();
    ASSERT_TRUE(registry.IsRegistered("p4kinds.Probe"));
    EXPECT_TRUE(registry.IsRegistered("n2sample.Spinner"));
    EXPECT_FALSE(registry.IsSingleton("p4kinds.Probe"));
    EXPECT_TRUE(registry.IsSingleton("p4kinds.Only"));

    const auto schema = registry.Describe("p4kinds.Probe");
    ASSERT_TRUE(schema.has_value());
    const std::vector<FieldKind> kinds = {FieldKind::Bool, FieldKind::Int, FieldKind::Float, FieldKind::String,
                                          FieldKind::Vector2, FieldKind::Vector3, FieldKind::Vector4,
                                          FieldKind::Quaternion, FieldKind::Color, FieldKind::Enum};
    ASSERT_EQ(schema->fields.size(), kinds.size());
    for (std::size_t i = 0; i < kinds.size(); ++i)
    {
        EXPECT_EQ(schema->fields[i].kind, kinds[i]) << schema->fields[i].name;
        EXPECT_TRUE(schema->fields[i].container.empty());
    }
    EXPECT_EQ(schema->fields[kCount].range, (std::pair<double, double>{-10.0, 10.0}));
    EXPECT_TRUE(schema->fields[kCount].replicated);
    EXPECT_FALSE(schema->fields[kFlag].replicated);
    EXPECT_EQ(schema->fields[kRatio].tooltip, "a ratio");
    EXPECT_TRUE(schema->fields[kThree].hidden);
    EXPECT_EQ(schema->fields[kMode].enumOptions, (std::vector<std::string>{"Off", "On", "Auto"}));
    // Plugin-qualified, and never of a component type's form
    EXPECT_EQ(schema->fields[kMode].typeName, "p4kinds.Probe.mode");
    EXPECT_FALSE(Plugins::IsPluginComponentTypeName(schema->fields[kMode].typeName));
    EXPECT_EQ(schema->defaults,
              (json{{"isActive", true}, {"flag", true}, {"count", 3}, {"ratio", 0.5}, {"name", "abc"},
                    {"two", {{"x", 1.0}, {"y", 2.0}}}, {"three", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}}},
                    {"four", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}, {"w", 0.0}}},
                    {"turn", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}, {"w", 1.0}}},
                    {"tint", {{"r", 0.0}, {"g", 0.0}, {"b", 0.0}, {"a", 0.0}}}, {"mode", "On"}}));
    EXPECT_TRUE(g_events.empty()) << "describing a type makes no instance";

    // Registering is over once the plugin has started
    ASSERT_NE(g_kindsHost, nullptr);
    Description late;
    late.component.name = "Late";
    EXPECT_NE(g_kindsHost->register_component(g_kindsHost->context, &late.component), 0);
    EXPECT_FALSE(registry.IsRegistered("p4kinds.Late"));
}

TEST_F(PluginComponentTest, StridesAndSizesOfANewerHeaderAreStepped)
{
    Load("p4stride", &Stride);
    const auto schema = ComponentRegistry::Instance().Describe("p4stride.Two");
    ASSERT_TRUE(schema.has_value());
    EXPECT_EQ(schema->defaults, (json{{"isActive", true}, {"first", 1}, {"second", 2}}));
}

TEST_F(PluginComponentTest, ABadDescriptionIsRefusedWithTheReasonAndNothingStays)
{
    const auto edit = [](const std::function<void(Description &)> &change)
    {
        return [change](const n2_host *host, Description &d)
        {
            change(d);
            return host->register_component(host->context, &d.component);
        };
    };
    static const char *const kTwice[] = {"a", "a"};
    static char kLong[] = "123456789";
    static const char *const kNotUtf8[] = {"Off", "\xE9t\xE9", "Auto"}; // Latin-1
    static char kSurrogate[] = "\xED\xA0\x80";                          // U+D800
    const std::vector<std::pair<std::function<int(const n2_host *, Description &)>, std::string>> cases = {
        {[](const n2_host *host, Description &) { return host->register_component(host->context, nullptr); },
         "struct_size"},
        {edit([](Description &d) { d.component.struct_size = 8; }), "struct_size"},
        {edit([](Description &d) { d.component.name = nullptr; }), "a component name"},
        {edit([](Description &d) { d.component.name = "a.b"; }), "a component name"},
        {edit([](Description &d) { d.component.flags = 8; }), "unknown flags"},
        {edit([](Description &d) { d.component.field_count = N2_PLUGIN_MAX_FIELDS + 1; }), "more than 64 fields"},
        {edit([](Description &d) { d.component.fields = nullptr; }), "field_size"},
        {edit([](Description &d) { d.component.field_size = 16; }), "field_size"},
        {edit([](Description &d) { d.fields[kFlag].name = "1st"; }), "a field name"},
        {edit([](Description &d) { d.fields[kFlag].name = "uuid"; }), "reserved"},
        {edit([](Description &d) { d.fields[kFlag].name = "scriptData"; }), "reserved"},
        {edit([](Description &d) { d.fields[kFlag].name = "count"; }), "declared twice"},
        {edit([](Description &d) { d.fields[kFlag].kind = 11; }), "unknown kind"},
        {edit([](Description &d) { d.fields[kFlag].kind = 0; }), "unknown kind"},
        {edit([](Description &d) { d.fields[kFlag].flags = 16; }), "unknown flags"},
        {edit([](Description &d) { d.fields[kFlag].reserved = 1; }), "reserved is not 0"},
        {edit([](Description &d) { d.fields[kFlag].flags = N2_FIELD_RANGE; }), "only an int or a float"},
        {edit([](Description &d) { d.fields[kCount].default_value.integer = 11; }), "outside the range"},
        {edit([](Description &d) { d.fields[kCount].minimum = 11.0; }), "the range"},
        {edit([](Description &d) { d.fields[kCount].replication_step = 1.0; }), "replication_step"},
        {edit([](Description &d) { d.fields[kRatio].replication_step = -1.0; }), "replication_step"},
        {edit([](Description &d) { d.fields[kRatio].default_value.number[0] = std::numeric_limits<double>::infinity(); }),
         "the default"},
        {edit([](Description &d) { d.fields[kMode].default_value.integer = 3; }), "the default"},
        {edit([](Description &d) { d.fields[kMode].option_count = 0; }), "1 to 256 options"},
        {edit([](Description &d) { d.fields[kMode].options = kTwice; d.fields[kMode].option_count = 2;
                                   d.fields[kMode].default_value.integer = 0; }), "listed twice"},
        {edit([](Description &d) { d.fields[kFlag].options = kModes; }), "only an enum"},
        {edit([](Description &d) { d.fields[kName].default_value.text = {kLong, 9, 8}; }), "longer than the capacity"},
        {edit([](Description &d) { d.fields[kName].default_value.text = {nullptr, 2, 8}; }), "longer than the capacity"},
        {edit([](Description &d) { d.fields[kName].default_value.text.capacity = N2_PLUGIN_MAX_TEXT + 1; }), "4096"},
        // Not UTF-8: a stray continuation byte, an overlong form, a surrogate
        {edit([](Description &d) { d.fields[kRatio].tooltip = "a \x80 ratio"; }), "the tooltip is not UTF-8"},
        {edit([](Description &d) { d.fields[kRatio].tooltip = "\xC0\xAF"; }), "the tooltip is not UTF-8"},
        {edit([](Description &d) { d.fields[kMode].options = kNotUtf8; }), "an option is not UTF-8"},
        {edit([](Description &d) { d.fields[kName].default_value.text = {kSurrogate, 3, 8}; }), "the default"},
        {[](const n2_host *host, Description &d)
         {
             (void)host->register_component(host->context, &d.component);
             return host->register_component(host->context, &d.component);
         },
         "registered twice"},
    };
    for (const auto &[broken, expected] : cases)
    {
        g_break = broken;
        const auto loaded = PluginRegistry::Instance().Register(&Broken);
        ASSERT_FALSE(loaded.has_value()) << expected;
        EXPECT_NE(loaded.error().find(expected), std::string::npos) << loaded.error();
        EXPECT_EQ(PluginRegistry::Instance().Find("p4broken"), nullptr);
        EXPECT_FALSE(ComponentRegistry::Instance().IsRegistered("p4broken.Probe"));
    }
    g_break = nullptr;
}

namespace
{
    int Forgotten(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4forget";
        n2_field field{};
        Describe(field, "level", N2_FIELD_FLOAT);
        n2_component component{};
        component.struct_size = sizeof(n2_component);
        component.field_size = sizeof(n2_field);
        component.name = "Gone";
        component.fields = &field;
        component.field_count = 1;
        return host->register_component(host->context, &component);
    }
}

TEST_F(PluginComponentTest, ForgettingAPluginForATestUnregistersItsComponentTypes)
{
    PluginRegistry &plugins = PluginRegistry::Instance();
    ComponentRegistry &types = ComponentRegistry::Instance();
    (void)plugins.ForgetForTesting("p4forget"); // a repeated run of this test in one process
    const std::uint64_t before = Network::HashRegistry(Network::PrefabTable());

    const auto loaded = plugins.Register(&Forgotten);
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    ASSERT_TRUE(types.IsRegistered("p4forget.Gone"));
    EXPECT_NE(Network::HashRegistry(Network::PrefabTable()), before);

    ASSERT_TRUE(plugins.ForgetForTesting("p4forget"));
    EXPECT_EQ(plugins.Find("p4forget"), nullptr);
    EXPECT_FALSE(types.IsRegistered("p4forget.Gone"));
    EXPECT_EQ(Network::HashRegistry(Network::PrefabTable()), before) << "nothing of the plugin is left in the hash";
    EXPECT_FALSE(plugins.ForgetForTesting("p4forget"));

    // Its type can be registered again, as the stateful-plugin tests rely on
    const auto again = plugins.Register(&Forgotten);
    ASSERT_TRUE(again.has_value()) << again.error();
    EXPECT_TRUE(types.IsRegistered("p4forget.Gone"));
    EXPECT_TRUE(plugins.ForgetForTesting("p4forget"));
    EXPECT_FALSE(types.IsRegistered("p4forget.Gone"));
}

TEST_F(PluginComponentTest, PluginTypeNamesAreAPluginAndAComponent)
{
    EXPECT_EQ(Plugins::PluginNameOfComponentType("n2sample.Spinner"), "n2sample");
    EXPECT_EQ(Plugins::PluginNameOfComponentType("a-b_1.C_2"), "a-b_1");
    for (const char *name : {"Light", "NoSuchComponent", ".Spinner", "n2sample.", "a.b.c", "a b.C", "a.1c", "a.C-d", ""})
    {
        EXPECT_FALSE(Plugins::IsPluginComponentTypeName(name)) << name;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Saving, loading and the inspector's edits

TEST_F(PluginComponentTest, SaveAndLoadKeepEveryKind)
{
    const GameObject::Ptr object = GameObject::Create("Saved");
    PluginComponent *probe = Add(*object, "p4kinds.Probe");
    ASSERT_NE(probe, nullptr);
    const json edits = {{"flag", false},
                        {"count", -7},
                        {"ratio", 0.125},
                        {"name", "saved"},
                        {"two", {{"x", 3.5}, {"y", -4.0}}},
                        {"three", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}},
                        {"four", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}, {"w", 4.0}}},
                        {"turn", {{"x", 0.0}, {"y", 1.0}, {"z", 0.0}, {"w", 0.0}}},
                        {"tint", {{"r", 0.25}, {"g", 0.5}, {"b", 0.75}}},
                        {"mode", "Auto"}};
    probe->SetEditorFields(edits, nullptr);
    probe->SetActive(false);

    const json saved = object->Serialize();
    const json &data = saved.at("components").at(0).at("data");
    EXPECT_EQ(saved.at("components").at(0).at("type"), "p4kinds.Probe");
    EXPECT_EQ(data.at("isActive"), false);
    EXPECT_EQ(data.at("count"), -7);
    EXPECT_EQ(data.at("tint").at("a"), 1.0) << "a colour without alpha is opaque";
    EXPECT_EQ(data.at("mode"), "Auto");

    const GameObject::Ptr loaded = GameObject::Deserialize(json::parse(saved.dump()));
    PluginComponent *copy = FirstPluginComponent(*loaded);
    ASSERT_NE(copy, nullptr);
    EXPECT_FALSE(copy->IsMissing());
    EXPECT_EQ(loaded->Serialize().dump(), saved.dump());
    EXPECT_TRUE(g_events.empty()) << "saving and loading run no plugin code";
}

TEST_F(PluginComponentTest, SavedValuesAFieldCannotTakeAndUnknownKeysAreKept)
{
    const json data = {{"uuid", kComponentId},
                       {"isActive", true},
                       {"count", "seven"},                                  // another type
                       {"name", "far too long a name"},                     // over the capacity
                       {"two", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}},       // a key a Vector2 would drop
                       {"mode", "Sideways"},                                // not an option
                       {"removed", {{"deep", json::array({1, 2, 3})}}}};    // no field of this version
    const GameObject::Ptr object = GameObject::Deserialize(ObjectWith("p4kinds.Probe", data));
    PluginComponent *probe = FirstPluginComponent(*object);
    ASSERT_NE(probe, nullptr);
    EXPECT_FALSE(probe->IsMissing());

    json saved = probe->Serialize();
    for (const auto &[key, value] : data.items())
    {
        EXPECT_EQ(saved.at(key), value) << key;
    }
    EXPECT_EQ(saved.at("ratio"), 0.5) << "a field the data lacks has its default";

    // Setting one replaces what was kept for it alone
    probe->SetEditorFields({{"count", 2}}, nullptr);
    saved = probe->Serialize();
    EXPECT_EQ(saved.at("count"), 2);
    EXPECT_EQ(saved.at("mode"), "Sideways");

    // A callback that leaves a field alone keeps what was saved; one that writes it replaces it (name, two)
    probe->OnAttach();
    g_behaviour = Behaviour::Idle;
    probe->OnUpdate();
    EXPECT_EQ(probe->Serialize().at("name"), "far too long a name");
    g_behaviour = Behaviour::Change;
    probe->OnUpdate();
    saved = probe->Serialize();
    EXPECT_EQ(saved.at("name"), "upd");
    EXPECT_EQ(saved.at("two"), (json{{"x", 2.0}, {"y", 2.0}})) << "from the default the plugin saw";
    EXPECT_EQ(saved.at("mode"), "Sideways");
    EXPECT_EQ(saved.at("removed"), data.at("removed"));
    probe->OnDestroy();
}

TEST_F(PluginComponentTest, EditorValuesAreClampedAndCheckedAllOrNothing)
{
    const GameObject::Ptr object = GameObject::Create("Edited");
    PluginComponent *probe = Add(*object, "p4kinds.Probe");
    ASSERT_NE(probe, nullptr);
    probe->SetEditorFields({{"count", 50}}, nullptr);
    EXPECT_EQ(probe->Serialize().at("count"), 10);

    const json before = probe->Serialize();
    EXPECT_THROW(probe->SetEditorFields({{"count", 1}, {"name", "123456789"}}, nullptr), std::invalid_argument);
    EXPECT_THROW(probe->SetEditorFields({{"count", 1}, {"mode", "Sideways"}}, nullptr), std::invalid_argument);
    EXPECT_THROW(probe->SetEditorFields({{"turn", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}, {"w", 0.0}}}}, nullptr),
                 std::invalid_argument);
    EXPECT_EQ(probe->Serialize(), before);
    EXPECT_TRUE(ValidateFieldValues(probe->DescribeFields(), {{"flag", 3}}).has_value());
}

// ---------------------------------------------------------------------------------------------------------------------
// Lifecycle

TEST_F(PluginComponentTest, TheCallbacksFollowTheComponentsLife)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-lifecycle");
    const GameObject::Ptr object = GameObject::Create("Alive");
    PluginComponent *probe = Add(*object, "p4kinds.Probe");
    ASSERT_NE(probe, nullptr);
    scene->AddRootGameObject(object);
    EXPECT_TRUE(g_events.empty());

    scene->ProcessAttachQueue();
    EXPECT_EQ(g_delta, 0.0);
    scene->Update();
    EXPECT_EQ(g_delta, static_cast<double>(Time::GetDeltaTime()));
    scene->FixedUpdate();
    EXPECT_EQ(g_delta, static_cast<double>(Time::GetFixedDeltaTime()));
    scene->LateUpdate();
    object->SetActive(false);
    scene->Update(); // inactive: nothing
    object->SetActive(true);
    EXPECT_EQ(probe->Serialize().at("count"), 4);
    EXPECT_EQ(probe->Serialize().at("name"), "upd");
    ASSERT_TRUE(object->RemoveComponent(probe));

    EXPECT_EQ(g_events, (std::vector<std::string>{"create", "attach", "update", "fixed", "late", "disable", "enable",
                                                  "disable", "destroy", "free"}));
    EXPECT_TRUE(g_userSeen);
}

TEST_F(PluginComponentTest, ASceneTornDownFreesItsInstances)
{
    const auto attachedIn = [](Scene &scene, const char *name)
    {
        const GameObject::Ptr object = GameObject::Create(name);
        PluginComponent *probe = Add(*object, "p4kinds.Probe");
        scene.AddRootGameObject(object);
        scene.ProcessAttachQueue();
        return probe;
    };
    const std::vector<std::string> lifetime{"create", "attach", "disable", "destroy", "free"};

    // Cleared, as a scene change and an unload clear it
    const std::unique_ptr<Scene> cleared = Scene::Create("plugin-clear");
    ASSERT_NE(attachedIn(*cleared, "Cleared"), nullptr);
    EXPECT_EQ(g_events, (std::vector<std::string>{"create", "attach"}));
    cleared->Clear();
    EXPECT_EQ(g_events, lifetime);

    // Dropped after it ran, without a Clear
    g_events.clear();
    std::unique_ptr<Scene> dropped = Scene::Create("plugin-drop");
    ASSERT_NE(attachedIn(*dropped, "Dropped"), nullptr);
    dropped.reset();
    EXPECT_EQ(g_events, lifetime);
    EXPECT_TRUE(g_userSeen);
}

TEST_F(PluginComponentTest, AComponentThatNeverAttachedRunsNothing)
{
    // A scene opened for editing attaches nothing
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-edit");
    scene->SetEditMode(true);
    const GameObject::Ptr object = GameObject::Create("Edited");
    PluginComponent *probe = Add(*object, "p4kinds.Probe");
    ASSERT_NE(probe, nullptr);
    scene->AddRootGameObject(object);
    scene->Update();
    object->SetActive(false);
    object->SetActive(true);
    ASSERT_TRUE(object->RemoveComponent(probe));

    // Nor does one on an object in no scene
    const GameObject::Ptr loose = GameObject::Create("Loose");
    Add(*loose, "p4kinds.Probe");
    loose->SetActive(false);
    loose->SetActive(true);
    EXPECT_TRUE(g_events.empty());
}

TEST_F(PluginComponentTest, AFailedCallbackChangesNothingAndABadValueIsDropped)
{
    const GameObject::Ptr object = GameObject::Create("Failing");
    PluginComponent *probe = Add(*object, "p4kinds.Probe");
    ASSERT_NE(probe, nullptr);
    probe->OnAttach();
    const json before = probe->Serialize();

    g_behaviour = Behaviour::Fail;
    probe->OnUpdate();
    probe->OnUpdate();
    EXPECT_EQ(probe->Serialize(), before);

    g_behaviour = Behaviour::Bad;
    probe->OnUpdate();
    json expected = before;
    expected["count"] = 5; // the one value the field could take
    EXPECT_EQ(probe->Serialize(), expected);
    probe->OnDestroy();
    probe->OnUpdate();
    EXPECT_EQ(std::ranges::count(g_events, std::string("update")), 3) << "nothing runs after the destruction";
    EXPECT_EQ(std::ranges::count(g_events, std::string("free")), 1);
}

TEST_F(PluginComponentTest, AComponentWithoutAnInstanceGetsNoCallback)
{
    const GameObject::Ptr object = GameObject::Create("Empty");
    PluginComponent *none = Add(*object, "p4kinds.NoInstance");
    ASSERT_NE(none, nullptr);
    none->OnAttach();
    none->OnUpdate();
    none->OnDestroy();
    EXPECT_TRUE(g_events.empty());
}

TEST_F(PluginComponentTest, TheSamplesSpinnerTurnsItsAngle)
{
    const GameObject::Ptr object = GameObject::Create("Spinning");
    PluginComponent *spinner = Add(*object, "n2sample.Spinner");
    ASSERT_NE(spinner, nullptr);
    EXPECT_EQ(spinner->Serialize().at("speed"), 90.0);
    EXPECT_EQ(spinner->Serialize().at("label"), "spinner");
    // Speed 0: the result doesn't depend on the frame's length
    spinner->SetEditorFields({{"speed", 0.0}, {"angle", 725.0}}, nullptr);
    spinner->OnAttach();
    spinner->OnUpdate();
    json saved = spinner->Serialize();
    EXPECT_EQ(saved.at("angle"), 5.0);
    EXPECT_EQ(saved.at("turns"), 2);
    EXPECT_EQ(saved.at("updates"), 1);
    spinner->SetEditorFields({{"angle", -10.0}}, nullptr);
    spinner->OnUpdate();
    saved = spinner->Serialize();
    EXPECT_EQ(saved.at("angle"), 350.0);
    EXPECT_EQ(saved.at("turns"), 1);
    EXPECT_EQ(saved.at("updates"), 2);
    spinner->OnDestroy();
}

#ifdef N2_SAMPLE_PLUGIN_PATH

TEST_F(PluginComponentTest, ASharedLibrarysComponentRunsAcrossTheBoundary)
{
    if (PluginRegistry::Instance().Find("n2sample_shared") == nullptr)
    {
        const auto loaded = PluginRegistry::Instance().Load(std::filesystem::path(N2_SAMPLE_PLUGIN_PATH));
        ASSERT_TRUE(loaded.has_value()) << loaded.error();
    }
    const GameObject::Ptr object = GameObject::Create("Shared");
    PluginComponent *spinner = Add(*object, "n2sample_shared.Spinner");
    ASSERT_NE(spinner, nullptr);
    spinner->SetEditorFields({{"speed", 0.0}, {"angle", 365.0}}, nullptr);
    spinner->OnAttach();
    spinner->OnUpdate();
    EXPECT_EQ(spinner->Serialize().at("angle"), 5.0);
    EXPECT_EQ(spinner->Serialize().at("label"), "spinner");
    spinner->OnDestroy();
}

#endif

// ---------------------------------------------------------------------------------------------------------------------
// A missing plugin

namespace
{
    /// Saved data of a component of a plugin that is never loaded, with every shape of value
    json AbsentData()
    {
        return {{"uuid", kComponentId},
                {"isActive", false},
                {"flag", true},
                {"count", 7},
                {"big", 18446744073709551615ull},
                {"ratio", 2.0},
                {"name", "kept"},
                {"two", {{"x", 1.5}, {"y", 2}}},
                {"three", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}},
                {"four", {{"w", 1.0}, {"x", 0.0}, {"y", 0.0}, {"z", 0.0}}},
                {"tint", {{"r", 1.0}, {"g", 0.5}, {"b", 0.0}, {"a", 1.0}}},
                {"deep", {{"a", json::array({1, 2, json{{"b", nullptr}}})}}},
                {"nothing", nullptr}};
    }
}

TEST_F(PluginComponentTest, AMissingPluginsComponentKeepsItsDataAndShowsItReadOnly)
{
    const std::uint64_t hash = Network::HashRegistry(Network::PrefabTable());
    json source = ObjectWith("p4absent.Thing", AbsentData());
    source["components"][0]["prefabSource"] = "00000000-0000-4000-8000-000000000009";
    const GameObject::Ptr object = GameObject::Deserialize(source);
    PluginComponent *missing = FirstPluginComponent(*object);
    ASSERT_NE(missing, nullptr);
    EXPECT_TRUE(missing->IsMissing());
    EXPECT_EQ(missing->GetTypeName(), "p4absent.Thing");
    EXPECT_EQ(object->Serialize().at("components").dump(), source.at("components").dump())
        << "saved as it was read, number types included";

    const std::vector<FieldInfo> fields = missing->DescribeFields();
    EXPECT_EQ(fields.size(), AbsentData().size() - 2) << "every key but uuid and isActive";
    for (const FieldInfo &field : fields)
    {
        EXPECT_TRUE(field.readOnly) << field.name;
        EXPECT_FALSE(field.replicated) << field.name;
    }
    const std::vector<std::pair<std::string, FieldKind>> kinds = {
        {"flag", FieldKind::Bool},       {"count", FieldKind::Int},     {"ratio", FieldKind::Float},
        {"name", FieldKind::String},     {"two", FieldKind::Vector2},   {"three", FieldKind::Vector3},
        {"four", FieldKind::Vector4},    {"tint", FieldKind::Color},    {"deep", FieldKind::Json},
        {"nothing", FieldKind::Json}};
    for (const auto &[name, kind] : kinds)
    {
        const FieldInfo *field = FieldNamed(fields, name);
        ASSERT_NE(field, nullptr) << name;
        EXPECT_EQ(field->kind, kind) << name;
    }
    const auto problem = ValidateFieldValues(fields, {{"count", 8}});
    ASSERT_TRUE(problem.has_value());
    EXPECT_NE(problem->find("read-only"), std::string::npos) << *problem;
    missing->SetEditorFields({{"count", 8}}, nullptr);
    EXPECT_EQ(missing->Serialize(), AbsentData());

    // It runs nothing, and a whole scene's round trip keeps it
    const std::unique_ptr<Scene> scene = Scene::Create("missing");
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    scene->Update();
    object->SetActive(false);
    object->SetActive(true);
    const json saved = scene->Serialize();
    const std::unique_ptr<Scene> again = Scene::FromJSON(json::parse(saved.dump()));
    ASSERT_NE(again, nullptr);
    EXPECT_EQ(again->Serialize().dump(), saved.dump());

    // Not a type of the process: it can't be added, and peers' registry hashes don't see it
    EXPECT_FALSE(ComponentRegistry::Instance().IsRegistered("p4absent.Thing"));
    EXPECT_EQ(Network::HashRegistry(Network::PrefabTable()), hash);
}

TEST_F(PluginComponentTest, ALoadedPluginWithoutTheComponentIsMissingTooAndOtherUnknownNamesStayDropped)
{
    const GameObject::Ptr object = GameObject::Deserialize(ObjectWith("n2sample.Wheel", {{"radius", 2}}));
    PluginComponent *wheel = FirstPluginComponent(*object);
    ASSERT_NE(wheel, nullptr);
    EXPECT_TRUE(wheel->IsMissing());
    EXPECT_EQ(wheel->Serialize().at("radius"), 2);

    const GameObject::Ptr dropped = GameObject::Deserialize(ObjectWith("NoSuchComponent", json::object()));
    EXPECT_TRUE(dropped->GetAllComponents().empty());
}

namespace
{
    constexpr const char *kPrefab = "00000000-0000-4000-8000-0000000000aa";
    constexpr const char *kRoot = "00000000-0000-4000-8000-0000000000a1";
    constexpr const char *kPart = "00000000-0000-4000-8000-0000000000a2";
    constexpr const char *kLink = "00000000-0000-4000-8000-0000000000b1";

    class OnePrefab final : public PrefabNesting::PrefabSource
    {
    public:
        explicit OnePrefab(json root) : _root(std::move(root)) {}
        const json *LoadRoot(const Math::UUID &prefab) override
        {
            return prefab.ToString() == kPrefab ? &_root : nullptr;
        }

    private:
        json _root;
    };

    /// A linked instance that overrides one value of the prefab's component: expanded, loaded, saved and collapsed
    /// again, as an editor opens and saves a scene
    void RoundTripAnOverride(const std::string &typeName, json prefabData, const std::string &field, const json &value)
    {
        prefabData["uuid"] = kPart;
        prefabData["isActive"] = true;
        json root = ObjectWith(typeName, prefabData);
        root["uuid"] = kRoot;
        OnePrefab source(root);
        const json link = {{"uuid", kLink},
                           {"name", "Instance"},
                           {"prefabInstance",
                            {{"prefab", kPrefab},
                             {"overrides", json::array({json{{"source", kRoot},
                                                             {"component", kPart},
                                                             {"path", field},
                                                             {"value", value}}})}}}};
        json expanded = link;
        PrefabNesting::ExpandReport report;
        PrefabNesting::Expand(expanded, source, report);
        ASSERT_EQ(report.errors, 0u);
        ASSERT_EQ(report.droppedChanges, 0u);

        const GameObject::Ptr instance = GameObject::Deserialize(expanded);
        ASSERT_EQ(instance->GetAllComponents().size(), 1u);
        json saved = instance->Serialize();
        EXPECT_EQ(saved.at("components").at(0).at("data").at(field), value);

        ASSERT_TRUE(PrefabNesting::Collapse(saved, source));
        EXPECT_EQ(saved.at("prefabInstance"), link.at("prefabInstance")) << saved.dump();
    }
}

TEST_F(PluginComponentTest, PrefabLinksAndOverridesSurviveAMissingPlugin)
{
    RoundTripAnOverride("p4absent.Thing", {{"speed", 1.0}, {"label", "prefab"}}, "speed", 9.5);
    // A field the prefab itself does not hold
    RoundTripAnOverride("p4absent.Thing", {{"speed", 1.0}}, "label", "mine");
}

TEST_F(PluginComponentTest, PrefabLinksAndOverridesWorkWithTheLoadedPlugin)
{
    // The prefab holds one field; the others are the plugin's defaults on both sides
    RoundTripAnOverride("n2sample.Spinner", {{"speed", 10.0}}, "label", "mine");
}

// ---------------------------------------------------------------------------------------------------------------------
// The network registry hash

namespace
{
    std::uint64_t HashOf(const std::vector<const Plugin *> &plugins)
    {
        Network::Fnv1a64 hash;
        Network::HashPluginComponents(hash, plugins);
        return hash.Value();
    }

    int OnlyFunctions(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4functions";
        return host->register_function(
            host->context, "nothing",
            [](void *, const n2_value *, std::uint32_t, n2_value *, char *, std::uint32_t) { return 0; }, nullptr);
    }

    /// A component that replicates nothing, so only the plugin's own part of the hash can see more than its name
    int Hashed(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4hashed";
        n2_component component{};
        component.struct_size = sizeof(n2_component);
        component.name = "Plain";
        return host->register_component(host->context, &component);
    }
}

TEST_F(PluginComponentTest, ThePluginsVersionAndFieldsAreHashedAndFunctionsAreNot)
{
    const Plugin &kinds = *PluginRegistry::Instance().Find("p4kinds");
    const Plugin &sample = *PluginRegistry::Instance().Find("n2sample");
    const std::uint64_t nothing = HashOf({});
    EXPECT_EQ(nothing, Network::Fnv1a64().Value()) << "nothing is fed without a plugin component";

    Plugin functions;
    functions.name = "functions";
    functions.version = "9";
    functions.functions.push_back({"f", nullptr, nullptr});
    EXPECT_EQ(HashOf({&functions}), nothing);

    const std::uint64_t base = HashOf({&kinds});
    EXPECT_NE(base, nothing);
    EXPECT_EQ(HashOf({&functions, &kinds}), base);
    EXPECT_EQ(HashOf({&kinds, &sample}), HashOf({&sample, &kinds})) << "the loading order does not matter";

    const auto changed = [&kinds](const std::function<void(Plugin &)> &change)
    {
        Plugin copy = kinds;
        change(copy);
        return HashOf({&copy});
    };
    EXPECT_EQ(changed([](Plugin &) {}), base);
    EXPECT_NE(changed([](Plugin &p) { p.version = "2"; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.name = "p4other"; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].name = "Other"; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components.pop_back(); }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields.pop_back(); }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kFlag].info.name = "other"; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kFlag].kind = N2_FIELD_INT; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kFlag].defaultValue.integer = 0; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kFlag].info.replicated = true; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kCount].info.range->second = 11.0; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kRatio].info.replicationStep = 0.1; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kName].textCapacity = 9; }), base);
    EXPECT_NE(changed([](Plugin &p) { p.components[0].fields[kMode].info.enumOptions[0] = "No"; }), base);
    EXPECT_EQ(changed([](Plugin &p) { p.components[0].fields[kRatio].info.tooltip = "other"; }), base);
    EXPECT_EQ(changed([](Plugin &p) { p.components[0].fields[kRatio].info.hidden = true; }), base);
}

TEST_F(PluginComponentTest, APeerWithAPluginComponentMoreIsRefusedAndOneWithFunctionsMoreIsNot)
{
    if (PluginRegistry::Instance().Find("p4hashed") != nullptr)
    {
        GTEST_SKIP() << "the plugin stays loaded: this test runs once in a process";
    }
    const Network::PrefabTable prefabs{};
    const Network::Fingerprint before = Network::MakeFingerprint("res://a.scene", 1, 0, prefabs);
    Load("p4functions", &OnlyFunctions);
    const Network::Fingerprint withFunctions = Network::MakeFingerprint("res://a.scene", 1, 0, prefabs);
    EXPECT_EQ(Network::CompareFingerprints(before, withFunctions), Network::JoinRefusal::None);
    Load("p4hashed", &Hashed);
    const Network::Fingerprint withComponent = Network::MakeFingerprint("res://a.scene", 1, 0, prefabs);
    EXPECT_EQ(Network::CompareFingerprints(before, withComponent), Network::JoinRefusal::Registry);
}

namespace
{
    const char *g_version = nullptr;

    int Versioned(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)host;
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4version";
        info->version = g_version;
        return 0;
    }
}

TEST_F(PluginComponentTest, APluginsVersionIsReadBoundedAndMustBePrintable)
{
    if (PluginRegistry::Instance().Find("p4version") != nullptr)
    {
        GTEST_SKIP() << "the plugin stays loaded: this test runs once in a process";
    }
    // Hashed into the join fingerprint and logged: a version is read no further than 65 bytes
    const std::string tooLong(65, '1');
    const char *const refused[] = {tooLong.c_str(), "1.0\n", "1.0\x1b[31m", "v\xC3\xA9", "v\xFF"};
    for (const char *version : refused)
    {
        g_version = version;
        const auto loaded = PluginRegistry::Instance().Register(&Versioned);
        ASSERT_FALSE(loaded.has_value()) << version;
        EXPECT_NE(loaded.error().find("its version must be printable ASCII of at most 64 characters"),
                  std::string::npos)
            << loaded.error();
        EXPECT_EQ(PluginRegistry::Instance().Find("p4version"), nullptr);
    }

    const std::string longest(64, '9');
    g_version = longest.c_str();
    const auto loaded = PluginRegistry::Instance().Register(&Versioned);
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    EXPECT_EQ((*loaded)->version, longest);
}

namespace
{
    const char *const kWideNames[] = {"f0",  "f1",  "f2",  "f3",  "f4",  "f5",  "f6",  "f7",  "f8",  "f9",
                                      "f10", "f11", "f12", "f13", "f14", "f15", "f16", "f17", "f18", "f19",
                                      "f20", "f21", "f22", "f23", "f24", "f25", "f26", "f27", "f28", "f29",
                                      "f30", "f31", "f32", "f33", "f34", "f35", "f36", "f37", "f38", "f39"};

    /// `count` replicated fields of one kind
    int RegisterReplicated(const n2_host *host, const char *name, const std::uint32_t kind, const std::uint32_t count)
    {
        std::vector<n2_field> fields(count);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            Describe(fields[i], kWideNames[i], kind, N2_FIELD_REPLICATED);
        }
        n2_component component{};
        component.struct_size = sizeof(n2_component);
        component.field_size = sizeof(n2_field);
        component.name = name;
        component.fields = fields.data();
        component.field_count = count;
        return host->register_component(host->context, &component);
    }

    int Wide(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p4wide";
        // One after the other: the order of the warnings
        int refused = RegisterReplicated(host, "Strings", N2_FIELD_STRING, 8); // 8 x 130 bytes: over 900
        refused += RegisterReplicated(host, "Flags", N2_FIELD_BOOL, 40);       // 40 of the 64 fields
        refused += RegisterReplicated(host, "Small", N2_FIELD_FLOAT, 4);
        return refused;
    }
}

TEST_F(PluginComponentTest, AComponentThatFillsMuchOfAnObjectsReplicationIsWarnedOfAtLoading)
{
    if (PluginRegistry::Instance().Find("p4wide") != nullptr)
    {
        GTEST_SKIP() << "the plugin stays loaded: this test runs once in a process";
    }
    std::vector<std::string> warnings;
    const std::size_t id = Logger::logEvent += [&warnings](const std::string_view message, Logger::LogLevel)
    {
        if (message.find("Component type 'p4wide.") != std::string_view::npos)
        {
            warnings.emplace_back(message);
        }
    };
    const auto loaded = PluginRegistry::Instance().Register(&Wide);
    Logger::logEvent -= id;
    ASSERT_TRUE(loaded.has_value()) << loaded.error() << ": a warning, not a refusal";
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_NE(warnings[0].find("'p4wide.Strings'"), std::string::npos) << warnings[0];
    EXPECT_NE(warnings[0].find("replicates nothing"), std::string::npos) << warnings[0];
    EXPECT_NE(warnings[1].find("'p4wide.Flags' replicates 40 field(s)"), std::string::npos) << warnings[1];
    EXPECT_NE(warnings[1].find("little room"), std::string::npos) << warnings[1];
}

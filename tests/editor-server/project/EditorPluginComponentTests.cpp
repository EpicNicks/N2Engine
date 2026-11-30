// Native plugin components through the editor server (issue #480 stage P4), with the commands the protocol already has:
// GetComponentTypes lists a loaded plugin's components, AddComponent and SetComponentFields edit them like any other, and
// a component whose plugin is not loaded keeps its data, refuses edits and survives duplicating, removing and undo. The
// plugin is the sample, linked in (EditorPluginSampleStatic.cpp) and loaded by the test itself.

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/Protocol.hpp>
#include <engine/GameObjectScene.hpp>
#include <engine/plugins/PluginRegistry.hpp>
#include <engine/sceneManagement/Scene.hpp>
#include <engine/sceneManagement/SceneManager.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    constexpr const char *kSpinner = "n2sample.Spinner";

    struct Reply
    {
        uint8_t type = 0xEE;
        std::vector<uint8_t> payload;

        [[nodiscard]] std::string Text() const { return {payload.begin(), payload.end()}; }
        [[nodiscard]] bool Is(const ResponseType expected) const { return type == static_cast<uint8_t>(expected); }
    };

    class EditorPluginComponentTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            if (Plugins::PluginRegistry::Instance().Find("n2sample") == nullptr)
            {
                const auto loaded = Plugins::PluginRegistry::Instance().Register(&n2_plugin_init_n2sample);
                ASSERT_TRUE(loaded.has_value()) << loaded.error();
            }
        }

        void SetUp() override
        {
            const Reply made = Send(CommandType::NewScene, Strings({"", "Plugin Components"}));
            ASSERT_TRUE(made.Is(ResponseType::SceneInfo)) << made.Text();
        }

        Reply Send(const CommandType type, const std::vector<uint8_t> &payload = {})
        {
            const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(type), payload);
            BufferReader r(frame);
            Reply reply;
            reply.type = r.ReadU8();
            const auto body = r.ReadBytes(r.ReadU32());
            reply.payload.assign(body.begin(), body.end());
            return reply;
        }

        static std::vector<uint8_t> Strings(const std::initializer_list<std::string> values)
        {
            BufferWriter w;
            for (const std::string &value : values)
                w.WriteString(value);
            return w.Release();
        }

        std::string Create(const std::string &name)
        {
            BufferWriter w;
            w.WriteString(name);
            w.WriteString("");
            w.WriteI32(-1);
            w.WriteString("");
            const Reply created = Send(CommandType::CreateEntityEx, w.Release());
            EXPECT_TRUE(created.Is(ResponseType::EntityCreated)) << created.Text();
            if (!created.Is(ResponseType::EntityCreated))
                return {};
            BufferReader r(created.payload);
            return r.ReadString();
        }

        Reply SetFields(const std::string &entity, const std::string &component, const json &values)
        {
            BufferWriter w;
            w.WriteString(entity);
            w.WriteString(component);
            WriteJson(w, values);
            return Send(CommandType::SetComponentFields, w.Release());
        }

        json Get(const std::string &entity, const std::string &component)
        {
            const Reply reply = Send(CommandType::GetComponent, Strings({entity, component}));
            EXPECT_TRUE(reply.Is(ResponseType::ComponentData)) << reply.Text();
            if (!reply.Is(ResponseType::ComponentData))
                return json::object();
            BufferReader r(reply.payload);
            return ReadJson(r);
        }

        json Types()
        {
            const Reply reply = Send(CommandType::GetComponentTypes);
            EXPECT_TRUE(reply.Is(ResponseType::ComponentTypes)) << reply.Text();
            if (!reply.Is(ResponseType::ComponentTypes))
                return json::array();
            BufferReader r(reply.payload);
            return ReadJson(r);
        }

        json Components(const std::string &entity)
        {
            const Reply reply = Send(CommandType::GetEntity, Strings({entity}));
            EXPECT_TRUE(reply.Is(ResponseType::EntityData)) << reply.Text();
            if (!reply.Is(ResponseType::EntityData))
                return json::array();
            BufferReader r(reply.payload);
            return ReadJson(r).at("components");
        }

        void ExpectError(const Reply &reply, const std::string &text)
        {
            EXPECT_TRUE(reply.Is(ResponseType::Error)) << reply.Text();
            EXPECT_NE(reply.Text().find(text), std::string::npos) << "expected '" << text << "' in: " << reply.Text();
        }

        EditorServer server;
    };

    json Named(const json &list, const char *key, const std::string &name)
    {
        for (const json &entry : list)
        {
            if (entry.at(key) == name)
                return entry;
        }
        ADD_FAILURE() << "nothing named " << name;
        return json::object();
    }
}

TEST_F(EditorPluginComponentTest, ALoadedPluginsComponentIsListedWithItsFieldsAndDefaults)
{
    const json spinner = Named(Types(), "typeName", kSpinner);
    ASSERT_TRUE(spinner.contains("fields"));
    EXPECT_EQ(spinner.at("singleton"), false);
    const json &fields = spinner.at("fields");
    const json speed = Named(fields, "name", "speed");
    EXPECT_EQ(speed.at("kind"), "Float");
    EXPECT_EQ(speed.at("displayName"), "Speed");
    EXPECT_EQ(speed.at("min"), 0.0);
    EXPECT_EQ(speed.at("max"), 3600.0);
    EXPECT_EQ(speed.at("tooltip"), "Degrees a second");
    EXPECT_EQ(Named(fields, "name", "turns").at("readOnly"), true);
    const json direction = Named(fields, "name", "direction");
    EXPECT_EQ(direction.at("kind"), "Enum");
    EXPECT_EQ(direction.at("enumOptions"), (json::array({"Forward", "Backward"})));
    EXPECT_EQ(Named(fields, "name", "label").at("kind"), "String");
    EXPECT_EQ(Named(fields, "name", "axis").at("kind"), "Vector3");
    EXPECT_EQ(Named(fields, "name", "tint").at("kind"), "Color");
    EXPECT_EQ(spinner.at("defaults").at("speed"), 90.0);
    EXPECT_EQ(spinner.at("defaults").at("direction"), "Forward");
}

TEST_F(EditorPluginComponentTest, ItIsAddedAndItsFieldsAreSetCheckedAndUndone)
{
    const std::string entity = Create("Spinning");
    const Reply added = Send(CommandType::AddComponent, Strings({entity, kSpinner}));
    ASSERT_TRUE(added.Is(ResponseType::ComponentAdded)) << added.Text();
    BufferReader r(added.payload);
    const std::string component = r.ReadString();
    EXPECT_EQ(ReadJson(r).at("label"), "spinner");

    const Reply set = SetFields(entity, component,
                                {{"speed", 5000.0}, {"direction", "Backward"}, {"axis", {{"x", 1.0}, {"y", 0.0}, {"z", 0.0}}}});
    ASSERT_TRUE(set.Is(ResponseType::ComponentData)) << set.Text();
    json values = Get(entity, component);
    EXPECT_EQ(values.at("speed"), 3600.0) << "clamped to the range";
    EXPECT_EQ(values.at("direction"), "Backward");
    EXPECT_EQ(values.at("axis").at("x"), 1.0);

    ExpectError(SetFields(entity, component, {{"turns", 3}}), "read-only");
    ExpectError(SetFields(entity, component, {{"direction", "Sideways"}}), "not one of");
    ExpectError(SetFields(entity, component, {{"wheels", 4}}), "Unknown field");
    // Longer than the 32 bytes the field holds: the component itself refuses it
    EXPECT_TRUE(SetFields(entity, component, {{"label", std::string(33, 'x')}}).Is(ResponseType::Error));
    EXPECT_EQ(Get(entity, component), values);

    ASSERT_TRUE(Send(CommandType::Undo).type != static_cast<uint8_t>(ResponseType::Error));
    EXPECT_EQ(Get(entity, component).at("speed"), 90.0);
    ASSERT_TRUE(Send(CommandType::Redo).type != static_cast<uint8_t>(ResponseType::Error));
    EXPECT_EQ(Get(entity, component), values);
    EXPECT_EQ(values.at("updates"), 0) << "a scene opened for editing runs no plugin code";
}

TEST_F(EditorPluginComponentTest, AMissingPluginsComponentIsKeptReadOnly)
{
    // As a scene file with a plugin this host did not load gives it
    const std::string componentId = "00000000-0000-4000-8000-0000000000c2";
    const json data = {{"uuid", componentId}, {"isActive", true},  {"speed", 2.5},
                       {"label", "kept"},     {"deep", {{"list", json::array({1, 2})}}}};
    const std::string entity = "00000000-0000-4000-8000-0000000000c1";
    SceneManager::GetCurSceneRef().AddRootGameObject(GameObject::Deserialize(
        json{{"uuid", entity},
             {"name", "Holder"},
             {"components", json::array({json{{"type", "p4absent.Thing"}, {"data", data}}})}}));

    const json components = Components(entity);
    ASSERT_EQ(components.size(), 1u);
    EXPECT_EQ(components[0].at("type"), "p4absent.Thing");
    EXPECT_EQ(components[0].at("values"), data);
    for (const json &type : Types())
    {
        EXPECT_NE(type.at("typeName"), "p4absent.Thing") << "a missing type can't be added, so it isn't listed";
    }
    ExpectError(Send(CommandType::AddComponent, Strings({entity, "p4absent.Thing"})), "Unknown component type");
    ExpectError(SetFields(entity, componentId, {{"speed", 3.0}}), "read-only");
    ExpectError(SetFields(entity, componentId, {{"isActive", false}}), "isn't registered");
    EXPECT_EQ(Get(entity, componentId), data);

    // A duplicate is a copy of the data under a new id
    const Reply duplicated = Send(CommandType::DuplicateEntity, Strings({entity}));
    ASSERT_TRUE(duplicated.Is(ResponseType::EntityCreated)) << duplicated.Text();
    BufferReader r(duplicated.payload);
    const json copies = Components(r.ReadString());
    ASSERT_EQ(copies.size(), 1u);
    json copy = copies[0].at("values");
    EXPECT_NE(copy.at("uuid"), componentId);
    copy["uuid"] = componentId;
    EXPECT_EQ(copy, data);

    ASSERT_TRUE(Send(CommandType::RemoveComponent, Strings({entity, componentId})).Is(ResponseType::Ok));
    EXPECT_TRUE(Components(entity).empty());
    ASSERT_TRUE(Send(CommandType::Undo).type != static_cast<uint8_t>(ResponseType::Error));
    EXPECT_EQ(Get(entity, componentId), data);
}

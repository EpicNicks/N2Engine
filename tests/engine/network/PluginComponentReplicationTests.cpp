// A native plugin's component over the network (issue #480 stage P4): its replicated fields travel as any component's
// do, through the proxy component's SerializeReplicated and ApplyReplicated. The plugin is the sample's Spinner, linked
// in (../plugins/NativePluginSampleStatic.cpp), so this runs on every platform. A rollback snapshot of one is its
// replicated fields too (CaptureObjectValues / ApplyObjectValues): the instance's own memory is in no snapshot.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "NetworkTestSupport.hpp"
#include "engine/network/NetworkClient.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/NetworkServer.hpp"
#include "engine/network/NetworkWorld.hpp"
#include "engine/network/ReplicationLayout.hpp"
#include "engine/network/n2net/SimTransport.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/ReferenceResolver.hpp"

using namespace N2Engine;
using namespace N2Engine::Network;
using namespace N2Engine::Network::Testing;
using nlohmann::json;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    constexpr std::uint32_t kProtocol = 0x4E32'504C;
    constexpr std::uint64_t kSceneHash = 0x9494'9494ull;
    constexpr const char *kScenePath = "res://plugin-replication.scene";

    /// A scene with one networked object that has a Spinner, and the world bound to it (destroyed before the scene)
    struct SpinnerSide
    {
        explicit SpinnerSide(const std::string &name) : scene(MakeScene(name, {1}))
        {
            const GameObject::Ptr object = FindByNumber(*scene, 1);
            spinner = dynamic_cast<Plugins::PluginComponent *>(
                object->AddComponent(ComponentRegistry::Instance().Create("n2sample.Spinner", *object)));
            bound = world.BindScene(*scene).has_value();
        }

        std::unique_ptr<Scene> scene;
        NetworkWorld world;
        Plugins::PluginComponent *spinner = nullptr;
        bool bound = false;
    };

    class PluginComponentReplicationTest : public ::testing::Test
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
    };
}

TEST_F(PluginComponentReplicationTest, TheReplicatedFieldsAreInTheObjectsLayout)
{
    SpinnerSide side("layout");
    ASSERT_NE(side.spinner, nullptr);
    const ObjectLayout layout = BuildObjectLayout(*FindByNumber(*side.scene, 1));
    ASSERT_TRUE(layout.usable);
    std::vector<std::string> names;
    for (const FieldInfo &field : layout.fields)
    {
        names.push_back(field.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"speed", "angle", "turns", "label"}));
}

TEST_F(PluginComponentReplicationTest, AClientReceivesWhatTheServersPluginWrote)
{
    N2Net::SimNetwork network(11);
    SpinnerSide serverSide("server");
    SpinnerSide clientSide("client");
    ASSERT_TRUE(serverSide.bound && clientSide.bound);
    ASSERT_NE(serverSide.spinner, nullptr);
    ASSERT_NE(clientSide.spinner, nullptr);

    N2Net::SimTransport &serverEndpoint = network.AddEndpoint();
    N2Net::SimTransport &clientEndpoint = network.AddEndpoint();
    network.Link(serverEndpoint.Id(), clientEndpoint.Id(), N2Net::SimLinkConfig{});

    NetworkServerOptions serverOptions;
    serverOptions.protocolId = kProtocol;
    serverOptions.scenePath = kScenePath;
    serverOptions.sceneHash = kSceneHash;
    serverOptions.prefabs = PrefabTable::Capture();
    NetworkServer server(serverEndpoint, serverSide.world, std::move(serverOptions));

    NetworkClientOptions clientOptions;
    clientOptions.protocolId = kProtocol;
    clientOptions.scenePath = kScenePath;
    clientOptions.sceneHash = kSceneHash;
    clientOptions.prefabs = PrefabTable::Capture();
    NetworkClient client(clientEndpoint, clientSide.world, std::move(clientOptions));

    const auto runUntil = [&](const auto &done)
    {
        for (int step = 0; step < 30000 && !done(); ++step)
        {
            network.Advance(1000);
            server.Update(network.NowMicros());
            client.Update(network.NowMicros());
        }
        return done();
    };
    ASSERT_TRUE(runUntil([&] { return client.IsJoined(); }));

    // The server's plugin runs: speed 0, so the result does not depend on the frame's length
    serverSide.spinner->SetEditorFields({{"speed", 0.0}, {"angle", 725.0}, {"label", "server"}}, nullptr);
    serverSide.spinner->OnAttach();
    serverSide.spinner->OnUpdate();
    const auto converged = [&]
    {
        const json theirs = clientSide.spinner->Serialize();
        return theirs.at("turns") == 2 && theirs.at("angle") == 5.0 && theirs.at("label") == "server" &&
               theirs.at("speed") == 0.0;
    };
    ASSERT_TRUE(runUntil(converged)) << clientSide.spinner->Serialize().dump();

    // What is not replicated stays the client's own
    EXPECT_EQ(serverSide.spinner->Serialize().at("updates"), 1);
    EXPECT_EQ(clientSide.spinner->Serialize().at("updates"), 0);
    serverSide.spinner->OnDestroy();
}

TEST_F(PluginComponentReplicationTest, ARollbackSnapshotPutsTheReplicatedFieldsBack)
{
    SpinnerSide side("rollback");
    ASSERT_NE(side.spinner, nullptr);
    GameObject &object = *FindByNumber(*side.scene, 1);
    const ObjectLayout layout = BuildObjectLayout(object);
    ASSERT_TRUE(layout.usable);

    side.spinner->SetEditorFields({{"speed", 10.0}, {"angle", 30.5}, {"turns", 2}, {"label", "before"}}, nullptr);
    const ObjectValues captured = CaptureObjectValues(layout, object);
    side.spinner->SetEditorFields({{"speed", 20.0}, {"angle", 40.0}, {"turns", 3}, {"label", "after"}}, nullptr);

    ReferenceResolver resolver;
    std::size_t refused = 0;
    EXPECT_TRUE(ApplyObjectValues(layout, object, captured, resolver, refused));
    EXPECT_EQ(refused, 0u);
    const json restored = side.spinner->Serialize();
    EXPECT_EQ(restored.at("speed"), 10.0);
    EXPECT_EQ(restored.at("angle"), 30.5);
    EXPECT_EQ(restored.at("turns"), 2);
    EXPECT_EQ(restored.at("label"), "before");
}

TEST_F(PluginComponentReplicationTest, ASavedValueTheFieldCannotTakeIsNeitherSnapshottedNorSent)
{
    SpinnerSide side("kept");
    ASSERT_NE(side.spinner, nullptr);
    GameObject &object = *FindByNumber(*side.scene, 1);
    // A scene saved "angle" as a string: the field keeps it for saving, and the plugin sees the default (0)
    side.spinner->Deserialize(json{{"angle", "x"}, {"turns", 4}, {"label", "saved"}});
    ASSERT_EQ(side.spinner->Serialize().at("angle"), "x");
    const ObjectLayout layout = BuildObjectLayout(object);
    ASSERT_TRUE(layout.usable);

    // Replication and a snapshot read the live value, not the kept one
    EXPECT_EQ(side.spinner->SerializeReplicated(layout.fields).at("angle"), 0.0);
    const ObjectState state = EncodeObjectState(layout, object, nullptr);
    ASSERT_EQ(state.fields.size(), 4u);
    EXPECT_FALSE(state.fields[1].empty()) << "the angle is sent";
    const ObjectValues captured = CaptureObjectValues(layout, object);
    ASSERT_EQ(captured.fields.size(), 4u);
    ASSERT_TRUE(captured.fields[1].has_value());
    EXPECT_EQ(*captured.fields[1], 0.0);

    side.spinner->SetEditorFields({{"speed", 20.0}, {"turns", 9}, {"label", "changed"}}, nullptr);
    ReferenceResolver resolver;
    std::size_t refused = 0;
    EXPECT_TRUE(ApplyObjectValues(layout, object, captured, resolver, refused));
    EXPECT_EQ(refused, 0u) << "every field of the component is restored";
    const json restored = side.spinner->Serialize();
    EXPECT_EQ(restored.at("speed"), 90.0);
    EXPECT_EQ(restored.at("turns"), 4);
    EXPECT_EQ(restored.at("label"), "saved");
    EXPECT_EQ(restored.at("angle"), "x") << "restoring the value the plugin already had keeps the saved one";
}

TEST_F(PluginComponentReplicationTest, AValueAFieldRefusesLeavesTheOtherFieldsApplied)
{
    SpinnerSide side("refused");
    ASSERT_NE(side.spinner, nullptr);
    EXPECT_THROW(side.spinner->ApplyReplicated(json{{"speed", 5.0}, {"label", 7}, {"turns", 2}}, nullptr),
                 std::invalid_argument);
    const json applied = side.spinner->Serialize();
    EXPECT_EQ(applied.at("speed"), 5.0);
    EXPECT_EQ(applied.at("turns"), 2);
    EXPECT_EQ(applied.at("label"), "spinner");
}

// A native plugin's component over the network (issue #480 stage P4): its replicated fields travel as any component's
// do, through the proxy component's SerializeReplicated and ApplyReplicated. The plugin is the sample's Spinner, linked
// in (../plugins/NativePluginSampleStatic.cpp), so this runs on every platform.

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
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

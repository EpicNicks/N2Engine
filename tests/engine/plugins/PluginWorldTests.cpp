// The world table of native plugin components (issue #480 stage P7a; docs/scripting-lua.html#native-world): handles,
// objects and transforms, as a component's callbacks see them. The plugins are one written here, whose callbacks run
// what each test gives them, and the sample (linked in: NativePluginSampleStatic.cpp), whose Mover moves its object and
// finds a child. A loaded plugin stays loaded, so every test copes with running after any other.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#if !defined(__EMSCRIPTEN__)
#include <thread>
#endif

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    // ----- the plugin "p7world": a component "Hand" whose callbacks run the test's script -----

    using Script = std::function<int(const n2_component_call &call)>;

    Script g_onUpdate;
    std::vector<std::string> g_events;
    const n2_world *g_world = nullptr;
    std::uint32_t g_callSize = 0;

    int HandUpdate(void *, const n2_component_call *call, char *, std::uint32_t)
    {
        g_callSize = call->struct_size;
        g_world = call->world;
        g_events.emplace_back("update");
        const int code = g_onUpdate ? g_onUpdate(*call) : 0;
        g_events.emplace_back("update over");
        return code;
    }

    int HandEnable(void *, const n2_component_call *, char *, std::uint32_t)
    {
        g_events.emplace_back("enable");
        return 0;
    }

    int HandDisable(void *, const n2_component_call *, char *, std::uint32_t)
    {
        g_events.emplace_back("disable");
        return 0;
    }

    int HandDestroy(void *, const n2_component_call *, char *, std::uint32_t)
    {
        g_events.emplace_back("destroy");
        return 0;
    }

    int World(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p7world";
        info->version = "1";
        n2_field count{};
        count.name = "count";
        count.kind = N2_FIELD_INT;
        n2_component hand{};
        hand.struct_size = sizeof(n2_component);
        hand.field_size = sizeof(n2_field);
        hand.name = "Hand";
        hand.fields = &count;
        hand.field_count = 1;
        hand.on_update = &HandUpdate;
        hand.on_enable = &HandEnable;
        hand.on_disable = &HandDisable;
        hand.on_destroy = &HandDestroy;
        return host->register_component(host->context, &hand);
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

    GameObject::Ptr Positioned(const std::string &name, const Math::Vector3 &position = {})
    {
        GameObject::Ptr object = GameObject::Create(name);
        object->CreatePositionable();
        object->GetPositionable()->SetLocalPosition(position);
        return object;
    }

    /// Runs `script` as the Hand's on_update on `hand`, once
    int RunOnce(PluginComponent &hand, Script script)
    {
        int result = -1;
        g_onUpdate = [&result, &script](const n2_component_call &call)
        {
            result = script(call);
            return 0;
        };
        hand.OnUpdate();
        g_onUpdate = nullptr;
        return result;
    }

    std::string NameOf(const n2_world &world, const n2_object object)
    {
        char buffer[256];
        std::uint32_t length = 0;
        if (world.get_name(world.context, object, buffer, sizeof(buffer), &length) != N2_OK)
        {
            return "<error>";
        }
        return buffer;
    }

    class PluginWorldTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            Load("p7world", &World);
            Load("n2sample", &n2_plugin_init_n2sample);
        }

        void SetUp() override
        {
            g_events.clear();
            g_onUpdate = nullptr;
            g_world = nullptr;
        }

        void TearDown() override { g_onUpdate = nullptr; }
    };
}

TEST_F(PluginWorldTest, ACallGivesItsObjectAndTheWorldAndAHandleStaysTheSame)
{
    const GameObject::Ptr object = GameObject::Create("Holder");
    PluginComponent *hand = Add(*object, "p7world.Hand");
    ASSERT_NE(hand, nullptr);
    hand->OnAttach();

    std::vector<n2_object> selves;
    for (int i = 0; i < 2; ++i)
    {
        RunOnce(*hand, [&selves](const n2_component_call &call)
        {
            selves.push_back(call.self);
            return 0;
        });
    }
    EXPECT_GE(g_callSize, offsetof(n2_component_call, world) + sizeof(const n2_world *));
    ASSERT_NE(g_world, nullptr);
    EXPECT_EQ(g_world, &Plugins::World());
    EXPECT_EQ(g_world->struct_size, sizeof(n2_world));
    ASSERT_EQ(selves.size(), 2u);
    EXPECT_NE(selves[0], 0u);
    EXPECT_EQ(selves[0], selves[1]);
    EXPECT_EQ(selves[0], Plugins::HandleOf(*object));
    EXPECT_EQ(Plugins::ObjectOf(selves[0]), object);
    hand->OnDestroy();
}

TEST_F(PluginWorldTest, NamesTagsAndActiveFlagsAreRead)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-world-names");
    const GameObject::Ptr parent = GameObject::Create("Parent");
    const GameObject::Ptr object = GameObject::Create("Holder of a long name");
    object->SetTag("Player");
    parent->AddChild(object);
    scene->AddRootGameObject(parent);
    PluginComponent *hand = Add(*object, "p7world.Hand");
    hand->OnAttach();

    RunOnce(*hand, [](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        char small[7];
        std::uint32_t length = 0;
        EXPECT_EQ(world.get_name(world.context, call.self, small, sizeof(small), &length), N2_OK);
        EXPECT_STREQ(small, "Holder") << "cut to the capacity, with its zero";
        EXPECT_EQ(length, 21u) << "the whole length";
        length = 0;
        EXPECT_EQ(world.get_name(world.context, call.self, nullptr, 0, &length), N2_OK);
        EXPECT_EQ(length, 21u);
        EXPECT_EQ(world.get_name(world.context, call.self, nullptr, 4, &length), N2_BAD_VALUE);
        char tag[32];
        EXPECT_EQ(world.get_tag(world.context, call.self, tag, sizeof(tag), nullptr), N2_OK);
        EXPECT_STREQ(tag, "Player");

        std::int32_t self = -1;
        std::int32_t inHierarchy = -1;
        EXPECT_EQ(world.get_active(world.context, call.self, &self, &inHierarchy), N2_OK);
        EXPECT_EQ(self, 1);
        EXPECT_EQ(inHierarchy, 1);
        return 0;
    });

    parent->SetActive(false);
    RunOnce(*hand, [](const n2_component_call &call)
    {
        std::int32_t self = -1;
        std::int32_t inHierarchy = -1;
        EXPECT_EQ(call.world->get_active(call.world->context, call.self, &self, nullptr), N2_OK);
        EXPECT_EQ(call.world->get_active(call.world->context, call.self, nullptr, &inHierarchy), N2_OK);
        EXPECT_EQ(self, 1);
        EXPECT_EQ(inHierarchy, 0);
        return 0;
    });
    hand->OnDestroy();
}

TEST_F(PluginWorldTest, TheHierarchyIsWalkedAndObjectsAreFound)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-world-find");
    const GameObject::Ptr root = GameObject::Create("Root");
    const GameObject::Ptr first = GameObject::Create("First");
    const GameObject::Ptr second = GameObject::Create("Second");
    const GameObject::Ptr deep = GameObject::Create("Deep");
    const GameObject::Ptr elsewhere = GameObject::Create("Elsewhere");
    elsewhere->SetTag("Goal");
    root->AddChild(first);
    root->AddChild(second);
    second->AddChild(deep);
    scene->AddRootGameObject(root);
    scene->AddRootGameObject(elsewhere);
    PluginComponent *hand = Add(*root, "p7world.Hand");
    hand->OnAttach();

    RunOnce(*hand, [&](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        void *const context = world.context;
        std::uint32_t count = 0;
        EXPECT_EQ(world.get_child_count(context, call.self, &count), N2_OK);
        EXPECT_EQ(count, 2u);
        n2_object child = 0;
        EXPECT_EQ(world.get_child(context, call.self, 1, &child), N2_OK);
        EXPECT_EQ(NameOf(world, child), "Second");
        EXPECT_EQ(child, Plugins::HandleOf(*second));
        EXPECT_EQ(world.get_child(context, call.self, 2, &child), N2_BAD_VALUE);
        EXPECT_EQ(child, Plugins::HandleOf(*second)) << "nothing is written on an error";

        n2_object parent = 99;
        EXPECT_EQ(world.get_parent(context, call.self, &parent), N2_OK);
        EXPECT_EQ(parent, 0u) << "a root";
        EXPECT_EQ(world.get_parent(context, child, &parent), N2_OK);
        EXPECT_EQ(parent, call.self);

        n2_object found = 99;
        EXPECT_EQ(world.find_child(context, call.self, "Deep", 0, &found), N2_OK);
        EXPECT_EQ(found, 0u) << "not a child";
        EXPECT_EQ(world.find_child(context, call.self, "Deep", 1, &found), N2_OK);
        EXPECT_EQ(NameOf(world, found), "Deep");
        EXPECT_EQ(world.find_child(context, call.self, nullptr, 0, &found), N2_BAD_VALUE);

        EXPECT_EQ(world.find_object(context, found, "Elsewhere", &found), N2_OK);
        EXPECT_EQ(found, Plugins::HandleOf(*elsewhere)) << "in the scene of the object given";
        EXPECT_EQ(world.find_object(context, call.self, "Nobody", &found), N2_OK);
        EXPECT_EQ(found, 0u);
        EXPECT_EQ(world.find_object_with_tag(context, call.self, "Goal", &found), N2_OK);
        EXPECT_EQ(found, Plugins::HandleOf(*elsewhere));
        const std::string tooLong(N2_WORLD_MAX_NAME + 1, 'a');
        EXPECT_EQ(world.find_object(context, call.self, tooLong.c_str(), &found), N2_BAD_VALUE);
        return 0;
    });

    // An object in no scene finds nothing in one
    const GameObject::Ptr loose = GameObject::Create("Loose");
    PluginComponent *looseHand = Add(*loose, "p7world.Hand");
    looseHand->OnAttach();
    RunOnce(*looseHand, [](const n2_component_call &call)
    {
        n2_object found = 99;
        EXPECT_EQ(call.world->find_object(call.world->context, call.self, "Root", &found), N2_OK);
        EXPECT_EQ(found, 0u);
        return 0;
    });
    looseHand->OnDestroy();
    hand->OnDestroy();
}

TEST_F(PluginWorldTest, TransformsAreReadAndSetInBothSpacesAndBadValuesAreRefused)
{
    const GameObject::Ptr parent = Positioned("Parent", {10.0f, 0.0f, 0.0f});
    const GameObject::Ptr object = Positioned("Moved", {1.0f, 2.0f, 3.0f});
    parent->AddChild(object, false);
    PluginComponent *hand = Add(*object, "p7world.Hand");
    hand->OnAttach();

    RunOnce(*hand, [](const n2_component_call &call)
    {
        const n2_world &world = *call.world;
        void *const context = world.context;
        double xyz[3] = {};
        EXPECT_EQ(world.get_position(context, call.self, N2_SPACE_LOCAL, xyz), N2_OK);
        EXPECT_EQ(xyz[0], 1.0);
        EXPECT_EQ(xyz[2], 3.0);
        EXPECT_EQ(world.get_position(context, call.self, N2_SPACE_WORLD, xyz), N2_OK);
        EXPECT_EQ(xyz[0], 11.0);

        const double world5[3] = {15.0, 0.0, 0.0};
        EXPECT_EQ(world.set_position(context, call.self, N2_SPACE_WORLD, world5), N2_OK);
        const double scale[3] = {2.0, 2.0, 2.0};
        EXPECT_EQ(world.set_scale(context, call.self, N2_SPACE_LOCAL, scale), N2_OK);
        // Not normalised as given: the engine stores the normalised one
        const double turn[4] = {0.0, 0.0, 2.0, 2.0};
        EXPECT_EQ(world.set_rotation(context, call.self, N2_SPACE_LOCAL, turn), N2_OK);
        double xyzw[4] = {};
        EXPECT_EQ(world.get_rotation(context, call.self, N2_SPACE_LOCAL, xyzw), N2_OK);
        EXPECT_NEAR(xyzw[2], std::sqrt(0.5), 1e-6);
        EXPECT_NEAR(xyzw[3], std::sqrt(0.5), 1e-6);

        const double zero[4] = {0.0, 0.0, 0.0, 0.0};
        const double nan[3] = {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
        const double huge[3] = {1e300, 0.0, 0.0};
        EXPECT_EQ(world.set_rotation(context, call.self, N2_SPACE_LOCAL, zero), N2_BAD_VALUE);
        EXPECT_EQ(world.set_position(context, call.self, N2_SPACE_LOCAL, nan), N2_BAD_VALUE);
        EXPECT_EQ(world.set_scale(context, call.self, N2_SPACE_LOCAL, huge), N2_BAD_VALUE);
        EXPECT_EQ(world.set_position(context, call.self, 7, world5), N2_BAD_VALUE) << "no such space";
        EXPECT_EQ(world.get_position(context, call.self, N2_SPACE_LOCAL, nullptr), N2_BAD_VALUE);
        return 0;
    });
    const Positionable &moved = *object->GetPositionable();
    EXPECT_EQ(moved.GetLocalPosition().x, 5.0f) << "a world position under a parent at x 10";
    EXPECT_EQ(moved.GetLocalPosition().y, 0.0f);
    EXPECT_EQ(moved.GetLocalScale().x, 2.0f);
    EXPECT_NEAR(moved.GetLocalRotation().GetW(), std::sqrt(0.5), 1e-6);

    // An object without a transform
    const GameObject::Ptr bare = GameObject::Create("Bare");
    PluginComponent *bareHand = Add(*bare, "p7world.Hand");
    bareHand->OnAttach();
    RunOnce(*bareHand, [](const n2_component_call &call)
    {
        double xyz[3] = {};
        double xyzw[4] = {};
        EXPECT_EQ(call.world->get_position(call.world->context, call.self, N2_SPACE_LOCAL, xyz), N2_NO_TRANSFORM);
        EXPECT_EQ(call.world->set_scale(call.world->context, call.self, N2_SPACE_WORLD, xyz), N2_NO_TRANSFORM);
        EXPECT_EQ(call.world->get_rotation(call.world->context, call.self, N2_SPACE_WORLD, xyzw), N2_NO_TRANSFORM);
        return 0;
    });
    bareHand->OnDestroy();
    hand->OnDestroy();
}

TEST_F(PluginWorldTest, AStaleHandleAnswersGoneAndNoNumberIsGivenTwice)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-world-stale");
    const GameObject::Ptr holder = Positioned("Holder");
    GameObject::Ptr target = Positioned("Target");
    holder->AddChild(target);
    scene->AddRootGameObject(holder);
    scene->ProcessAttachQueue();
    PluginComponent *hand = Add(*holder, "p7world.Hand");
    hand->OnAttach();

    n2_object kept = 0;
    RunOnce(*hand, [&kept](const n2_component_call &call)
    {
        EXPECT_EQ(call.world->find_child(call.world->context, call.self, "Target", 0, &kept), N2_OK);
        // Destroyed at the end of the frame, as by a script: still there during this callback
        EXPECT_EQ(call.world->destroy(call.world->context, kept), N2_OK);
        EXPECT_EQ(call.world->destroy(call.world->context, kept), N2_OK) << "again: nothing more";
        return NameOf(*call.world, kept) == "Target" ? 0 : 1;
    });
    ASSERT_NE(kept, 0u);
    EXPECT_FALSE(target->IsTornDown());
    scene->ProcessDestroyed();
    ASSERT_TRUE(target->IsTornDown());

    const auto everyFunctionIsGone = [](const n2_world &world, const n2_object stale)
    {
        void *const context = world.context;
        char text[8];
        std::int32_t flag = 0;
        std::uint32_t count = 0;
        n2_object other = 0;
        double xyz[3] = {};
        double xyzw[4] = {0.0, 0.0, 0.0, 1.0};
        EXPECT_EQ(world.get_name(context, stale, text, sizeof(text), nullptr), N2_GONE);
        EXPECT_EQ(world.get_tag(context, stale, text, sizeof(text), nullptr), N2_GONE);
        EXPECT_EQ(world.get_active(context, stale, &flag, &flag), N2_GONE);
        EXPECT_EQ(world.set_active(context, stale, 1), N2_GONE);
        EXPECT_EQ(world.get_parent(context, stale, &other), N2_GONE);
        EXPECT_EQ(world.get_child_count(context, stale, &count), N2_GONE);
        EXPECT_EQ(world.get_child(context, stale, 0, &other), N2_GONE);
        EXPECT_EQ(world.find_child(context, stale, "x", 1, &other), N2_GONE);
        EXPECT_EQ(world.find_object(context, stale, "x", &other), N2_GONE);
        EXPECT_EQ(world.find_object_with_tag(context, stale, "x", &other), N2_GONE);
        EXPECT_EQ(world.destroy(context, stale), N2_GONE);
        EXPECT_EQ(world.get_position(context, stale, N2_SPACE_LOCAL, xyz), N2_GONE);
        EXPECT_EQ(world.set_position(context, stale, N2_SPACE_LOCAL, xyz), N2_GONE);
        EXPECT_EQ(world.get_rotation(context, stale, N2_SPACE_LOCAL, xyzw), N2_GONE);
        EXPECT_EQ(world.set_rotation(context, stale, N2_SPACE_LOCAL, xyzw), N2_GONE);
        EXPECT_EQ(world.get_scale(context, stale, N2_SPACE_LOCAL, xyz), N2_GONE);
        EXPECT_EQ(world.set_scale(context, stale, N2_SPACE_LOCAL, xyz), N2_GONE);
    };

    // Torn down but still held here, then freed: gone either way, also for 0 and a number never given
    RunOnce(*hand, [&](const n2_component_call &call)
    {
        everyFunctionIsGone(*call.world, kept);
        everyFunctionIsGone(*call.world, 0);
        everyFunctionIsGone(*call.world, kept + 1000000);
        return 0;
    });
    target.reset();
    const GameObject::Ptr next = GameObject::Create("Next");
    const n2_object nextHandle = Plugins::HandleOf(*next);
    EXPECT_GT(nextHandle, kept) << "a new object takes a new number";
    RunOnce(*hand, [&](const n2_component_call &call)
    {
        everyFunctionIsGone(*call.world, kept);
        return 0;
    });
    EXPECT_EQ(Plugins::HandleOf(*next), nextHandle);

    // A scene that is unloaded takes its objects' handles with it
    const n2_object self = Plugins::HandleOf(*holder);
    hand->OnDestroy();
    const GameObject::Ptr observer = GameObject::Create("Observer");
    PluginComponent *observing = Add(*observer, "p7world.Hand");
    observing->OnAttach();
    scene->Clear();
    RunOnce(*observing, [&](const n2_component_call &call)
    {
        everyFunctionIsGone(*call.world, self);
        return 0;
    });
    observing->OnDestroy();
}

TEST_F(PluginWorldTest, OutsideACallbackAndOnAnotherThreadTheWorldAnswersNotNow)
{
    const GameObject::Ptr object = Positioned("Holder");
    PluginComponent *hand = Add(*object, "p7world.Hand");
    hand->OnAttach();
    n2_object self = 0;
    RunOnce(*hand, [&self](const n2_component_call &call)
    {
        self = call.self;
#if !defined(__EMSCRIPTEN__)
        // A thread of the plugin's own, inside the callback
        int fromThread = -1;
        std::thread worker([&] {
            double xyz[3] = {};
            fromThread = call.world->get_position(call.world->context, call.self, N2_SPACE_LOCAL, xyz);
        });
        worker.join();
        EXPECT_EQ(fromThread, N2_NOT_NOW);
#endif
        return 0;
    });
    ASSERT_NE(g_world, nullptr);
    double xyz[3] = {7.0, 7.0, 7.0};
    EXPECT_EQ(g_world->get_position(g_world->context, self, N2_SPACE_LOCAL, xyz), N2_NOT_NOW);
    EXPECT_EQ(xyz[0], 7.0) << "nothing is written";
    EXPECT_EQ(g_world->set_position(g_world->context, self, N2_SPACE_LOCAL, xyz), N2_NOT_NOW);
    EXPECT_EQ(object->GetPositionable()->GetLocalPosition().x, 0.0f);
    n2_object parent = 5;
    EXPECT_EQ(g_world->get_parent(g_world->context, self, &parent), N2_NOT_NOW);
    EXPECT_EQ(g_world->destroy(g_world->context, self), N2_NOT_NOW);
    EXPECT_FALSE(object->IsDestroyed());
    hand->OnDestroy();
}

TEST_F(PluginWorldTest, SetActiveTakesEffectWhenTheCallbackReturnsSoNoCallbackIsReentered)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-world-active");
    const GameObject::Ptr object = GameObject::Create("Holder");
    PluginComponent *hand = Add(*object, "p7world.Hand");
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    g_events.clear();

    g_onUpdate = [](const n2_component_call &call)
    {
        std::int32_t self = -1;
        EXPECT_EQ(call.world->set_active(call.world->context, call.self, 0), N2_OK);
        EXPECT_EQ(call.world->get_active(call.world->context, call.self, &self, nullptr), N2_OK);
        EXPECT_EQ(self, 1) << "the old value until the callback returns";
        return 0;
    };
    hand->OnUpdate();
    EXPECT_FALSE(object->IsActive());
    EXPECT_EQ(g_events, (std::vector<std::string>{"update", "update over", "disable"}));

    // Applied also after a failed callback, in the order asked: off, then on again
    g_events.clear();
    g_onUpdate = [](const n2_component_call &call)
    {
        call.world->set_active(call.world->context, call.self, 1);
        call.world->set_active(call.world->context, call.self, 0);
        call.world->set_active(call.world->context, call.self, 1);
        return 1;
    };
    hand->OnUpdate();
    EXPECT_TRUE(object->IsActive());
    EXPECT_EQ(g_events, (std::vector<std::string>{"update", "update over", "enable", "disable", "enable"}))
        << "the object was inactive: each of the three changes it";
    g_onUpdate = nullptr;
}

TEST_F(PluginWorldTest, TheSamplesMoverMovesItsObjectAndFindsItsChildAgain)
{
    const std::unique_ptr<Scene> scene = Scene::Create("plugin-world-mover");
    const GameObject::Ptr object = Positioned("Moving", {1.0f, 0.0f, 0.0f});
    GameObject::Ptr marker = Positioned("Marker");
    object->AddChild(marker, false);
    scene->AddRootGameObject(object);
    PluginComponent *mover = Add(*object, "n2sample.Mover");
    ASSERT_NE(mover, nullptr);
    EXPECT_EQ(mover->Serialize().at("target"), "Marker");
    mover->SetEditorFields({{"velocity", {{"x", 0.0}, {"y", 0.0}, {"z", 4.0}}}, {"lift", 3.0}}, nullptr);
    mover->OnAttach();
    mover->OnUpdate();

    const float delta = Time::GetDeltaTime();
    const Math::Vector3 position = object->GetPositionable()->GetLocalPosition();
    EXPECT_EQ(position.x, 1.0f);
    EXPECT_FLOAT_EQ(position.z, static_cast<float>(4.0 * static_cast<double>(delta)));
    EXPECT_EQ(marker->GetPositionable()->GetLocalPosition().y, 3.0f);
    EXPECT_EQ(mover->Serialize().at("found"), true);

    // The child it keeps is destroyed: the handle answers N2_GONE, and the next one of that name is found
    object->RemoveChild(marker);
    marker->Destroy();
    scene->ProcessDestroyed();
    marker.reset();
    mover->OnUpdate();
    EXPECT_EQ(mover->Serialize().at("found"), false);
    const GameObject::Ptr another = Positioned("Marker");
    object->AddChild(another, false);
    mover->OnUpdate();
    EXPECT_EQ(mover->Serialize().at("found"), true);
    EXPECT_EQ(another->GetPositionable()->GetLocalPosition().y, 3.0f);
    mover->OnDestroy();
}

#ifdef N2_SAMPLE_PLUGIN_PATH

TEST_F(PluginWorldTest, ASharedLibrarysMoverReachesTheWorldAcrossTheBoundary)
{
    if (PluginRegistry::Instance().Find("n2sample_shared") == nullptr)
    {
        const auto loaded = PluginRegistry::Instance().Load(std::filesystem::path(N2_SAMPLE_PLUGIN_PATH));
        ASSERT_TRUE(loaded.has_value()) << loaded.error();
    }
    const GameObject::Ptr object = Positioned("Shared");
    const GameObject::Ptr marker = Positioned("Marker");
    object->AddChild(marker, false);
    PluginComponent *mover = Add(*object, "n2sample_shared.Mover");
    ASSERT_NE(mover, nullptr);
    mover->OnAttach();
    mover->OnUpdate();
    EXPECT_EQ(mover->Serialize().at("found"), true);
    EXPECT_EQ(marker->GetPositionable()->GetLocalPosition().y, 2.0f);
    EXPECT_FLOAT_EQ(object->GetPositionable()->GetLocalPosition().x, Time::GetDeltaTime());
    mover->OnDestroy();
}

#endif

TEST_F(PluginWorldTest, HandlesOfFreedObjectsAreSweptAway)
{
    const std::size_t before = Plugins::HandleCountForTesting();
    for (int i = 0; i < 3000; ++i)
    {
        const GameObject::Ptr passing = GameObject::Create("Passing");
        EXPECT_NE(Plugins::HandleOf(*passing), 0u);
    }
    // Swept each time the table doubled since the last sweep: never more than twice the live ones, or 1024
    EXPECT_LE(Plugins::HandleCountForTesting(), std::max<std::size_t>(2048, before * 2 + 1));
}

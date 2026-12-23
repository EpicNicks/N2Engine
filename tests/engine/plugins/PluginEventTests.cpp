// The physics and pointer callbacks of native plugin components, and engine_features (issue #480 stage P7b;
// docs/scripting-lua.html#native-events). A plugin written here records the contacts it is given; the sample's Counter
// (linked in: NativePluginSampleStatic.cpp) counts collisions and triggers on real 3D backends (every one this build
// has) and on Box2D, where the build has it. A loaded plugin stays loaded, so every test copes with running after any
// other.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Layers.hpp"
#include "engine/Positionable.hpp"
#include "engine/physics/PhysicsTypes.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Physics2DTypes.hpp"
#include "engine/physics2d/Physics2DWorld.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

#include "../physics/PhysicsTestFixture.hpp"

using namespace N2Engine;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;

extern "C" int n2_plugin_init_n2sample(N2_PLUGIN_ENTRY_PARAMETERS);

namespace
{
    // ----- the plugin "p7events": records every event and the contact it came with -----

    struct Seen
    {
        std::string what;
        n2_contact contact{};
        bool hadContact = false;
        n2_object self = 0;
        int nameCode = -1;     // what the world table answered to get_name(self) inside the callback
        std::string name;
    };

    std::vector<Seen> g_seen;

    int RecordContact(const char *what, const n2_component_call *call, const n2_contact *contact)
    {
        Seen seen;
        seen.what = what;
        seen.self = call->self;
        char name[64] = {};
        seen.nameCode = call->world->get_name(call->world->context, call->self, name, sizeof(name), nullptr);
        seen.name = name;
        // An event may change the world: the other object is switched off when the callback returns
        if (contact != nullptr && contact->other != 0 && std::string(what) == "collision_enter")
        {
            call->world->set_active(call->world->context, contact->other, 0);
        }
        if (contact != nullptr)
        {
            std::memcpy(&seen.contact, contact, sizeof(n2_contact));
            seen.hadContact = true;
        }
        g_seen.push_back(seen);
        return 0;
    }

#define N2_RECORD_CONTACT(name)                                                                                        \
    int name(void *, const n2_component_call *call, const n2_contact *contact, char *, std::uint32_t)                 \
    {                                                                                                                  \
        return RecordContact(#name, call, contact);                                                                   \
    }
#define N2_RECORD_POINTER(name)                                                                                        \
    int name(void *, const n2_component_call *call, char *, std::uint32_t)                                            \
    {                                                                                                                  \
        return RecordContact(#name, call, nullptr);                                                                   \
    }

    N2_RECORD_CONTACT(collision_enter)
    N2_RECORD_CONTACT(collision_stay)
    N2_RECORD_CONTACT(collision_exit)
    N2_RECORD_CONTACT(trigger_enter)
    N2_RECORD_CONTACT(trigger_stay)
    N2_RECORD_CONTACT(trigger_exit)
    N2_RECORD_CONTACT(collision_enter_2d)
    N2_RECORD_CONTACT(collision_stay_2d)
    N2_RECORD_CONTACT(collision_exit_2d)
    N2_RECORD_CONTACT(trigger_enter_2d)
    N2_RECORD_CONTACT(trigger_stay_2d)
    N2_RECORD_CONTACT(trigger_exit_2d)
    N2_RECORD_POINTER(mouse_enter)
    N2_RECORD_POINTER(mouse_exit)
    N2_RECORD_POINTER(mouse_down)
    N2_RECORD_POINTER(mouse_up)
    N2_RECORD_POINTER(mouse_up_as_button)

#undef N2_RECORD_CONTACT
#undef N2_RECORD_POINTER

    const n2_host *g_eventsHost = nullptr;

    /// Refuses an engine whose table lacks engine_features or N2_FEATURE_EVENTS, as a plugin that needs them should
    int Events(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        if (host->struct_size < offsetof(n2_host, engine_features) + sizeof(host->engine_features) ||
            (host->engine_features & N2_FEATURE_EVENTS) == 0)
        {
            std::snprintf(error, error_capacity, "needs an engine that calls component events");
            return 1;
        }
        g_eventsHost = host;
        info->abi = N2_PLUGIN_ABI;
        info->name = "p7events";
        info->version = "1";
        n2_component recorder{};
        recorder.struct_size = sizeof(n2_component);
        recorder.field_size = sizeof(n2_field);
        recorder.name = "Recorder";
        recorder.on_collision_enter = &collision_enter;
        recorder.on_collision_stay = &collision_stay;
        recorder.on_collision_exit = &collision_exit;
        recorder.on_trigger_enter = &trigger_enter;
        recorder.on_trigger_stay = &trigger_stay;
        recorder.on_trigger_exit = &trigger_exit;
        recorder.on_collision_enter_2d = &collision_enter_2d;
        recorder.on_collision_stay_2d = &collision_stay_2d;
        recorder.on_collision_exit_2d = &collision_exit_2d;
        recorder.on_trigger_enter_2d = &trigger_enter_2d;
        recorder.on_trigger_stay_2d = &trigger_stay_2d;
        recorder.on_trigger_exit_2d = &trigger_exit_2d;
        recorder.on_mouse_enter = &mouse_enter;
        recorder.on_mouse_exit = &mouse_exit;
        recorder.on_mouse_down = &mouse_down;
        recorder.on_mouse_up = &mouse_up;
        recorder.on_mouse_up_as_button = &mouse_up_as_button;
        return host->register_component(host->context, &recorder);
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

    std::int64_t IntOf(const PluginComponent &component, const char *field)
    {
        return component.Serialize().at(field).get<std::int64_t>();
    }

    // ----- a fake host table, to start a plugin as an engine with an older table would -----

    std::vector<std::string> g_registered;

    n2_host FakeHost(const std::uint32_t structSize, const std::uint64_t features)
    {
        n2_host host{};
        host.struct_size = structSize;
        host.abi = N2_PLUGIN_ABI;
        host.log = [](void *, std::int32_t, const char *) {};
        host.register_function = [](void *, const char *, n2_function, void *) { return 0; };
        host.register_component = [](void *, const n2_component *component)
        {
            g_registered.emplace_back(component->name);
            return 0;
        };
        host.register_state = [](void *, const n2_state_hooks *) { return 0; };
        host.engine_features = features;
        return host;
    }

    constexpr std::uint32_t kTableBeforeFeatures = static_cast<std::uint32_t>(offsetof(n2_host, engine_features));

    class PluginEventTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            Load("p7events", &Events);
            Load("n2sample", &n2_plugin_init_n2sample);
        }

        void SetUp() override
        {
            g_seen.clear();
            g_registered.clear();
        }
    };
}

TEST_F(PluginEventTest, TheEngineSaysWhatItOffersAndAPluginThatNeedsEventsRefusesAnOlderOne)
{
    ASSERT_NE(g_eventsHost, nullptr);
    ASSERT_GE(g_eventsHost->struct_size, offsetof(n2_host, engine_features) + sizeof(g_eventsHost->engine_features));
    EXPECT_EQ(g_eventsHost->engine_features & N2_FEATURE_WORLD, N2_FEATURE_WORLD);
    EXPECT_EQ(g_eventsHost->engine_features & N2_FEATURE_EVENTS, N2_FEATURE_EVENTS);
    constexpr std::uint64_t reach =
        N2_FEATURE_ENGINE_COMPONENTS | N2_FEATURE_SPAWN | N2_FEATURE_PHYSICS | N2_FEATURE_INPUT;
    EXPECT_EQ(g_eventsHost->engine_features & reach, reach);

    // The same plugin started by an engine whose table ends before engine_features, or that lacks the bit
    char error[N2_PLUGIN_ERROR_CAPACITY] = {};
    n2_plugin_info info{};
    info.struct_size = sizeof(n2_plugin_info);
    n2_host older = FakeHost(kTableBeforeFeatures, N2_FEATURE_EVENTS); // the bit is past the table: not read
    EXPECT_NE(Events(&older, &info, error, sizeof(error)), 0);
    EXPECT_STREQ(error, "needs an engine that calls component events");
    n2_host without = FakeHost(sizeof(n2_host), N2_FEATURE_WORLD);
    EXPECT_NE(Events(&without, &info, error, sizeof(error)), 0);
    EXPECT_TRUE(g_registered.empty());
}

TEST_F(PluginEventTest, TheSampleOffersItsCounterOnlyToAnEngineThatCallsEvents)
{
    char error[N2_PLUGIN_ERROR_CAPACITY] = {};
    n2_plugin_info info{};
    info.struct_size = sizeof(n2_plugin_info);
    n2_host older = FakeHost(kTableBeforeFeatures, 0);
    ASSERT_EQ(n2_plugin_init_n2sample(&older, &info, error, sizeof(error)), 0) << error;
    EXPECT_EQ(g_registered, (std::vector<std::string>{"Spinner", "Mover", "Dice"}))
        << "it still loads, without the Counter";

    g_registered.clear();
    n2_host current = FakeHost(sizeof(n2_host), N2_FEATURE_WORLD | N2_FEATURE_EVENTS);
    ASSERT_EQ(n2_plugin_init_n2sample(&current, &info, error, sizeof(error)), 0) << error;
    EXPECT_EQ(g_registered, (std::vector<std::string>{"Spinner", "Mover", "Counter", "Dice"}));
    EXPECT_TRUE(ComponentRegistry::Instance().IsRegistered("n2sample.Counter"));
}

TEST_F(PluginEventTest, EveryCallbackGetsItsEventAndTheContactFromTheReceiversSide)
{
    const GameObject::Ptr object = GameObject::Create("Receiver");
    const GameObject::Ptr other = GameObject::Create("Other");
    PluginComponent *recorder = Add(*object, "p7events.Recorder");
    ASSERT_NE(recorder, nullptr);
    recorder->OnAttach();

    Physics::Collision collision;
    collision.gameObject = object.get();
    collision.otherGameObject = other.get();
    collision.contacts.resize(2);
    collision.contacts[0].point = Math::Vector3(1.0f, 2.0f, 3.0f);
    collision.contacts[0].normal = Math::Vector3(0.0f, 1.0f, 0.0f);
    collision.relativeVelocity = Math::Vector3(0.0f, -4.0f, 0.5f);
    Physics::Trigger trigger;
    trigger.otherGameObject = other.get();
    Physics2D::Collision2D collision2d;
    collision2d.otherGameObject = other.get();
    collision2d.contacts.resize(1);
    collision2d.contacts[0].point = Math::Vector2(5.0f, 6.0f);
    collision2d.contacts[0].normal = Math::Vector2(-1.0f, 0.0f);
    collision2d.relativeVelocity = Math::Vector2(2.0f, 0.0f);
    Physics2D::Trigger2D trigger2d;
    trigger2d.otherGameObject = other.get();

    recorder->OnCollisionEnter(collision);
    EXPECT_FALSE(other->IsActive()) << "the set_active asked for in the event, applied when it returned";
    other->SetActive(true);
    recorder->OnCollisionStay(collision);
    recorder->OnCollisionExit(collision);
    recorder->OnTriggerEnter(trigger);
    recorder->OnTriggerStay(trigger);
    recorder->OnTriggerExit(trigger);
    recorder->OnCollisionEnter2D(collision2d);
    recorder->OnCollisionStay2D(collision2d);
    recorder->OnCollisionExit2D(collision2d);
    recorder->OnTriggerEnter2D(trigger2d);
    recorder->OnTriggerStay2D(trigger2d);
    recorder->OnTriggerExit2D(trigger2d);
    recorder->OnMouseEnter();
    recorder->OnMouseExit();
    recorder->OnMouseDown();
    recorder->OnMouseUpAsButton();
    recorder->OnMouseUp();
    // Not offered: these reach no plugin callback
    recorder->OnMouseOver();
    recorder->OnMouseDrag();

    std::vector<std::string> order;
    for (const Seen &seen : g_seen)
    {
        order.push_back(seen.what);
    }
    EXPECT_EQ(order, (std::vector<std::string>{"collision_enter", "collision_stay", "collision_exit", "trigger_enter",
                                               "trigger_stay", "trigger_exit", "collision_enter_2d",
                                               "collision_stay_2d", "collision_exit_2d", "trigger_enter_2d",
                                               "trigger_stay_2d", "trigger_exit_2d", "mouse_enter", "mouse_exit",
                                               "mouse_down", "mouse_up_as_button", "mouse_up"}));
    ASSERT_EQ(g_seen.size(), 17u);

    const n2_object otherHandle = Plugins::HandleOf(*other);
    const n2_contact &hit = g_seen[0].contact;
    EXPECT_EQ(hit.struct_size, sizeof(n2_contact));
    EXPECT_EQ(hit.other, otherHandle);
    EXPECT_EQ(hit.point_count, 2u);
    EXPECT_EQ(hit.point[0], 1.0);
    EXPECT_EQ(hit.point[2], 3.0);
    EXPECT_EQ(hit.normal[1], 1.0);
    EXPECT_EQ(hit.relative_velocity[1], -4.0);
    EXPECT_EQ(hit.relative_velocity[2], 0.5);

    const n2_contact &touch = g_seen[3].contact;
    EXPECT_EQ(touch.other, otherHandle);
    EXPECT_EQ(touch.point_count, 0u);
    EXPECT_EQ(touch.normal[1], 0.0);
    EXPECT_EQ(touch.relative_velocity[1], 0.0);

    const n2_contact &flat = g_seen[6].contact;
    EXPECT_EQ(flat.point_count, 1u);
    EXPECT_EQ(flat.point[0], 5.0);
    EXPECT_EQ(flat.point[1], 6.0);
    EXPECT_EQ(flat.point[2], 0.0);
    EXPECT_EQ(flat.normal[0], -1.0);
    EXPECT_EQ(flat.relative_velocity[0], 2.0);
    EXPECT_EQ(g_seen[9].contact.other, otherHandle);
    EXPECT_FALSE(g_seen[12].hadContact);
    // Every event reached the world table, with its own object
    for (const Seen &seen : g_seen)
    {
        EXPECT_EQ(seen.self, Plugins::HandleOf(*object)) << seen.what;
        EXPECT_EQ(seen.nameCode, N2_OK) << seen.what;
        EXPECT_EQ(seen.name, "Receiver") << seen.what;
    }

    // A contact with nobody on the other side (a collider that was removed)
    g_seen.clear();
    Physics::Collision alone;
    recorder->OnCollisionEnter(alone);
    ASSERT_EQ(g_seen.size(), 1u);
    EXPECT_EQ(g_seen[0].contact.other, 0u);
    EXPECT_EQ(g_seen[0].contact.point_count, 0u);
    recorder->OnDestroy();
}

TEST_F(PluginEventTest, NoEventReachesAComponentThatHasNotStartedOrHasEnded)
{
    const GameObject::Ptr object = GameObject::Create("Idle");
    PluginComponent *recorder = Add(*object, "p7events.Recorder");
    Physics::Collision collision;
    recorder->OnCollisionEnter(collision);
    recorder->OnMouseDown();
    recorder->OnAttach();
    recorder->OnDestroy();
    recorder->OnCollisionEnter(collision);
    recorder->OnMouseDown();
    EXPECT_TRUE(g_seen.empty());
}

TEST_F(PluginEventTest, TheSamplesCounterCountsEveryKindOfEvent)
{
    const GameObject::Ptr object = GameObject::Create("Counted");
    const GameObject::Ptr other = GameObject::Create("Other");
    PluginComponent *counter = Add(*object, "n2sample.Counter");
    ASSERT_NE(counter, nullptr);
    counter->OnAttach();
    Physics::Collision collision;
    collision.otherGameObject = other.get();
    collision.contacts.resize(1);
    collision.contacts[0].normal = Math::Vector3(0.0f, 0.0f, 1.0f);
    counter->OnCollisionEnter(collision);
    counter->OnTriggerEnter(Physics::Trigger{});
    counter->OnCollisionEnter2D(Physics2D::Collision2D{});
    counter->OnTriggerEnter2D(Physics2D::Trigger2D{});
    counter->OnTriggerEnter2D(Physics2D::Trigger2D{});
    counter->OnCollisionExit(collision);
    counter->OnMouseEnter();
    counter->OnMouseUpAsButton();
    EXPECT_EQ(IntOf(*counter, "collisions"), 1);
    EXPECT_EQ(IntOf(*counter, "triggers"), 1);
    EXPECT_EQ(IntOf(*counter, "collisions2d"), 1);
    EXPECT_EQ(IntOf(*counter, "triggers2d"), 2);
    EXPECT_EQ(IntOf(*counter, "touching"), 1) << "two begun, one ended";
    EXPECT_EQ(IntOf(*counter, "clicks"), 1);
    EXPECT_EQ(counter->Serialize().at("hovered"), true);
    counter->OnMouseExit();
    EXPECT_EQ(counter->Serialize().at("hovered"), false);
    EXPECT_EQ(counter->Serialize().at("normal"), (nlohmann::json{{"x", 0.0}, {"y", 0.0}, {"z", 0.0}}))
        << "the last collision begun was the 2D one, without a point";
    counter->OnDestroy();
}

#ifdef N2_PHYSICS_TEST_BACKENDS

namespace N2PhysicsTests
{
    template <typename Tag>
    class PluginPhysicsEventTest : public PhysicsCoreFixture<Tag>
    {
    protected:
        static void SetUpTestSuite()
        {
            PhysicsCoreFixture<Tag>::SetUpTestSuite();
            Load("n2sample", &n2_plugin_init_n2sample);
        }
    };

    TYPED_TEST_SUITE(PluginPhysicsEventTest, AllBackends, BackendNames);

    TYPED_TEST(PluginPhysicsEventTest, TheSamplesCounterCountsABallsLandingAndItsPassThroughATrigger)
    {
        this->SpawnFloor();
        const auto zone = this->Spawn("Zone", Vector3(0.0f, 2.5f, 0.0f));
        auto *zoneCollider = zone->template AddComponent<BoxCollider>();
        zoneCollider->SetSize(Vector3(4.0f, 1.0f, 4.0f));
        zoneCollider->SetIsTrigger(true);
        const auto ball = this->SpawnBall("Ball", Vector3(0.0f, 5.0f, 0.0f));
        PluginComponent *counter = Add(*ball, "n2sample.Counter");
        ASSERT_NE(counter, nullptr);

        this->Step(150);

        EXPECT_GE(IntOf(*counter, "collisions"), 1) << "it landed on the floor";
        EXPECT_EQ(IntOf(*counter, "touching"), 1) << "and rests there";
        EXPECT_GE(IntOf(*counter, "triggers"), 1) << "it fell through the zone";
        EXPECT_GT(counter->Serialize().at("normal").at("y").get<double>(), 0.9) << "the floor pushes up";
        EXPECT_EQ(IntOf(*counter, "collisions2d"), 0);
    }
}

#endif

#ifdef N2ENGINE_BOX2D_ENABLED

namespace
{
    class PluginPhysics2DEventTest : public ::testing::Test
    {
    protected:
        Scene *_scene = nullptr;

        static void SetUpTestSuite() { Load("n2sample", &n2_plugin_init_n2sample); }

        void SetUp() override
        {
            Layers::ResetToDefaults();
            Physics2D::Physics2DWorld::SetGravity(Math::Vector2(0.0f, -9.81f));
            SceneManager::AddScene(Scene::Create("PluginPhysics2DEvents"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            _scene = SceneManager::GetCurScene();
        }

        void TearDown() override
        {
            SceneManager::AddScene(Scene::Create("PluginPhysics2DEvents_Teardown"), true);
            SceneManager::ProcessAnyPendingSceneChange();
        }

        void Step(const int steps)
        {
            for (int i = 0; i < steps; ++i)
            {
                _scene->ProcessAttachQueue();
                ASSERT_EQ(Application::GetInstance().StepTicks(1), 1u);
                _scene->ProcessDestroyed();
            }
        }

        GameObject::Ptr Make(const std::string &name, const float x, const float y)
        {
            auto go = GameObject::Create(name);
            go->CreatePositionable();
            go->GetPositionable()->SetPosition(Math::Vector3(x, y, 0.0f));
            _scene->AddRootGameObject(go);
            return go;
        }
    };
}

TEST_F(PluginPhysics2DEventTest, TheSamplesCounterCountsALandingAndATriggerIn2D)
{
    auto floor = Make("Floor", 0.0f, -1.0f);
    floor->AddComponent<Physics2D::BoxCollider2D>()->SetHalfExtents(Math::Vector2(50.0f, 1.0f)); // its top at y = 0
    auto zone = Make("Zone", 0.0f, 2.0f);
    auto *zoneCollider = zone->AddComponent<Physics2D::BoxCollider2D>();
    zoneCollider->SetHalfExtents(Math::Vector2(2.0f, 0.5f));
    zoneCollider->SetIsTrigger(true);

    auto box = Make("Box", 0.0f, 4.0f);
    box->AddComponent<Physics2D::Rigidbody2D>()->SetBodyType(Physics2D::BodyType2D::Dynamic);
    box->AddComponent<Physics2D::BoxCollider2D>();
    PluginComponent *counter = Add(*box, "n2sample.Counter");
    ASSERT_NE(counter, nullptr);

    Step(150);

    EXPECT_GE(IntOf(*counter, "collisions2d"), 1) << "it landed";
    EXPECT_EQ(IntOf(*counter, "touching"), 1);
    EXPECT_EQ(IntOf(*counter, "triggers2d"), 1) << "it fell through the zone";
    EXPECT_GT(counter->Serialize().at("normal").at("y").get<double>(), 0.9);
    EXPECT_EQ(counter->Serialize().at("normal").at("z").get<double>(), 0.0);
    EXPECT_EQ(IntOf(*counter, "collisions"), 0);
}

#endif

TEST_F(PluginEventTest, ACallbackTheStructSizeCoversOnlyInPartIsLeftNull)
{
    n2_component described{};
    described.name = "Partial";
    described.on_collision_enter = &collision_enter;
    described.on_collision_stay = &collision_stay;
    // Ends one byte into on_collision_stay (on every target: 32-bit pointers too): enter is covered, stay is not
    described.struct_size = static_cast<std::uint32_t>(offsetof(n2_component, on_collision_stay) + 1);
    const auto type = Plugins::ReadPluginComponentType(&described);
    ASSERT_TRUE(type.has_value()) << type.error();
    EXPECT_EQ(type->functions.on_collision_enter, &collision_enter);
    EXPECT_EQ(type->functions.on_collision_stay, nullptr);
}

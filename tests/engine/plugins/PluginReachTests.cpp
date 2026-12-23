// What native plugins reach beyond their own fields and transforms (issue #563 stages N1 to N4; docs/scripting-lua.html
// #native-engine-components, #native-spawn, #native-physics and #native-input): the engine's components, making objects,
// physics and named input actions. Through n2plugin.hpp where it has a function for it, and the C table for what it cannot
// say. Prefabs and scripts, which need a project, are in ../scripting/LuaPluginReachTests.cpp.

#define N2_PLUGIN_STATIC 1
#include <n2plugin.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Layers.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/Window.hpp"
#include "engine/input/ActionMap.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/physics/CharacterController.hpp"
#include "engine/physics/Joint.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Physics2DWorld.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

#include "../physics/PhysicsTestFixture.hpp"

using namespace N2Engine;

namespace n2reach
{
    using Script = std::function<void(const n2::Object &)>;

    Script g_script;
    std::vector<std::string> g_events;

    /// Runs the test's script in its update
    struct Probe final : n2::Component
    {
        static constexpr const char *Name = "Probe";

        static void Describe(n2::Fields<Probe> &) {}

        void OnAttach() { g_events.emplace_back("attach " + Self().Name()); }
        void OnEnable() { g_events.emplace_back("enable " + Self().Name()); }
        void OnDisable() { g_events.emplace_back("disable " + Self().Name()); }
        void OnUpdate(double)
        {
            if (g_script)
            {
                g_script(Self());
            }
        }
    };

    struct Only final : n2::Component
    {
        static constexpr const char *Name = "Only";
        static constexpr bool Singleton = true;

        std::int32_t number = 1;

        static void Describe(n2::Fields<Only> &fields) { fields.Add("number", &Only::number); }
    };
}

N2_PLUGIN_ENTRY(n2reach)
{
    return n2::RegisterPlugin(host, info, error, error_capacity, "n2reach", "1",
                              [](n2::Plugin &plugin)
                              {
                                  plugin.Add<n2reach::Probe>();
                                  plugin.Add<n2reach::Only>();
                              });
}

namespace
{
    using Plugins::PluginRegistry;

    void LoadReach()
    {
        if (PluginRegistry::Instance().Find("n2reach") == nullptr)
        {
            const auto loaded = PluginRegistry::Instance().Register(&n2_plugin_init_n2reach, "n2reach");
            ASSERT_TRUE(loaded.has_value()) << loaded.error();
        }
    }

    Component *AddProbe(GameObject &object)
    {
        return object.AddComponent(ComponentRegistry::Instance().Create("n2reach.Probe", object));
    }

    /// Runs `script` in the probe's update, once. A refusal it does not expect fails the test.
    void RunOnce(Component &probe, const n2reach::Script &script)
    {
        bool ran = false;
        n2reach::g_script = [&](const n2::Object &self)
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
        probe.OnUpdate();
        n2reach::g_script = nullptr;
        EXPECT_TRUE(ran);
    }

    /// The code `work` throws, or N2_OK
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

    /// The names of the objects hit, in order
    std::string NamesOf(const std::vector<n2::Hit> &hits)
    {
        std::string names;
        for (const n2::Hit &hit : hits)
        {
            names += (names.empty() ? "" : " ") + hit.object.Name();
        }
        return names;
    }

    class PluginReachTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite() { LoadReach(); }

        void SetUp() override
        {
            Layers::ResetToDefaults();
            n2reach::g_events.clear();
            _scene = Scene::Create("PluginReach");
            _object = GameObject::Create("Holder");
            _object->CreatePositionable();
            _scene->AddRootGameObject(_object);
            _probe = AddProbe(*_object);
            _scene->ProcessAttachQueue();
        }

        void Run(const n2reach::Script &script) { RunOnce(*_probe, script); }

        std::unique_ptr<Scene> _scene;
        GameObject::Ptr _object;
        Component *_probe = nullptr;
    };
}

// ----- making objects -----

TEST_F(PluginReachTest, MakesObjectsInTheSceneAndUnderAnother)
{
    _object->GetPositionable()->SetPosition(Math::Vector3(5.0f, 0.0f, 0.0f));
    Run([](const n2::Object &self)
    {
        const n2::Object root = self.CreateInScene("Bullet");
        EXPECT_TRUE(root.IsAlive());
        EXPECT_EQ(root.Name(), "Bullet");
        EXPECT_FALSE(root.Parent());
        EXPECT_EQ(root.Position(), (n2::Vector3{0.0, 0.0, 0.0}));
        EXPECT_EQ(self.FindInScene("Bullet"), root) << "it is in the scene at once";
        root.SetTag("Shot");
        root.SetName("Bullet 1");
        root.SetLayer(9);
        root.SetPosition({1.0, 2.0, 3.0});

        const n2::Object child = self.CreateChild("Muzzle");
        EXPECT_EQ(child.Parent(), self);
        EXPECT_EQ(child.Position(), (n2::Vector3{5.0, 0.0, 0.0})) << "at its parent's place";
        EXPECT_EQ(self.ChildCount(), 1u);
        EXPECT_EQ(child.Layer(), 0);
        EXPECT_EQ(CodeOf([&] { child.SetLayer(32); }), N2_BAD_VALUE);
        self.SetLayer(4, true);
        EXPECT_EQ(child.Layer(), 4);
    });
    const GameObject::Ptr bullet = _scene->FindGameObjectWithTag("Shot");
    ASSERT_NE(bullet, nullptr);
    EXPECT_EQ(bullet->GetName(), "Bullet 1");
    EXPECT_EQ(bullet->GetLayer(), 9);
    EXPECT_EQ(bullet->GetPositionable()->GetPosition(), Math::Vector3(1.0f, 2.0f, 3.0f));
}

TEST_F(PluginReachTest, RefusesAPlaceThatIsGoneOrInNoScene)
{
    const GameObject::Ptr doomed = GameObject::Create("Doomed");
    _scene->AddRootGameObject(doomed);
    const GameObject::Ptr loose = GameObject::Create("Loose");
    Component *const looseProbe = AddProbe(*loose);
    looseProbe->OnAttach();

    Run([](const n2::Object &self)
    {
        const n2::Object target = self.FindInScene("Doomed");
        ASSERT_TRUE(target);
        target.Destroy();
        EXPECT_EQ(CodeOf([&] { static_cast<void>(n2::Object(0).CreateInScene("x")); }), N2_GONE);
        const n2_world &world = *n2::detail::world;
        n2_object made = 7;
        EXPECT_EQ(world.create_object(world.context, self.Handle(), 0, nullptr, &made), N2_BAD_VALUE);
        EXPECT_EQ(world.create_object(world.context, self.Handle(), 0, "x", nullptr), N2_BAD_VALUE);
        EXPECT_EQ(made, 7u);
    });
    _scene->ProcessDestroyed();
    Run([](const n2::Object &self) { EXPECT_FALSE(self.FindInScene("Doomed")); });

    RunOnce(*looseProbe, [](const n2::Object &self)
    {
        EXPECT_EQ(CodeOf([&] { static_cast<void>(self.CreateInScene("x")); }), N2_BAD_VALUE) << "it is in no scene";
    });
    looseProbe->OnDestroy();
}

TEST_F(PluginReachTest, MovesUnderAnotherParentWhenTheCallbackIsOver)
{
    const GameObject::Ptr parent = GameObject::Create("Parent");
    parent->CreatePositionable();
    parent->GetPositionable()->SetPosition(Math::Vector3(10.0f, 0.0f, 0.0f));
    _scene->AddRootGameObject(parent);
    parent->SetActive(false);
    _object->GetPositionable()->SetPosition(Math::Vector3(1.0f, 0.0f, 0.0f));
    n2reach::g_events.clear();

    Run([](const n2::Object &self)
    {
        const n2::Object under = self.FindInScene("Parent");
        self.SetParent(under);
        EXPECT_FALSE(self.Parent()) << "not yet";
        EXPECT_EQ(CodeOf([&] { self.SetParent(self); }), N2_BAD_VALUE);
        n2reach::g_events.emplace_back("callback over");
    });
    EXPECT_EQ(_object->GetParent(), parent);
    EXPECT_EQ(_object->GetPositionable()->GetPosition(), Math::Vector3(1.0f, 0.0f, 0.0f)) << "kept in the world";
    EXPECT_EQ(n2reach::g_events, (std::vector<std::string>{"callback over", "disable Holder"}))
        << "its parent is inactive, so it was disabled, and not inside the callback";

    Run([](const n2::Object &self)
    {
        EXPECT_EQ(CodeOf([&] { self.Parent().SetParent(self); }), N2_BAD_VALUE) << "under its own child";
        self.SetParent({}, false);
    });
    EXPECT_EQ(_object->GetParent(), nullptr);
    EXPECT_EQ(_object->GetPositionable()->GetPosition(), Math::Vector3(-9.0f, 0.0f, 0.0f)) << "its local place was kept";
}

// ----- components -----

TEST_F(PluginReachTest, AddsTheEnginesComponentsAndAPluginsAndSetsThemUpBeforeTheyStart)
{
    n2reach::g_events.clear();
    Run([](const n2::Object &self)
    {
        const n2::Object lamp = self.CreateInScene("Lamp");
        const n2::ComponentRef light = lamp.AddComponent("Light");
        ASSERT_TRUE(light);
        EXPECT_EQ(light.Type(), "Light");
        EXPECT_EQ(light.Owner(), lamp);
        light.Set("intensity", 2.5);
        light.Set("type", std::string("Point"));
        lamp.AddComponent("n2reach.Probe");
        lamp.AddComponent("n2reach.Only").Set("number", 7);
        n2reach::g_events.emplace_back("callback over");

        const std::vector<n2::ComponentRef> components = lamp.Components();
        ASSERT_EQ(components.size(), 3u);
        EXPECT_EQ(components[0], light);
        EXPECT_EQ(components[1].Type(), "n2reach.Probe");
        EXPECT_EQ(components[2].Get<int>("number"), 7);
        EXPECT_EQ(lamp.FindComponent("Light"), light);

        EXPECT_EQ(CodeOf([&] { lamp.AddComponent("n2reach.Only"); }), N2_REFUSED) << "one to an object";
        EXPECT_EQ(CodeOf([&] { lamp.AddComponent("Lamp"); }), N2_REFUSED) << "no such type";
        EXPECT_EQ(CodeOf([&] { lamp.AddComponent("n2absent.Thing"); }), N2_REFUSED);
        EXPECT_EQ(CodeOf([&] { lamp.AddComponent("NetworkObject"); }), N2_REFUSED);
        EXPECT_EQ(lamp.Components().size(), 3u);
    });
    const GameObject::Ptr lamp = _scene->FindGameObject("Lamp");
    ASSERT_NE(lamp, nullptr);
    const auto *light = lamp->GetComponent<Rendering::Light>();
    ASSERT_NE(light, nullptr);
    EXPECT_FLOAT_EQ(light->intensity, 2.5f);
    EXPECT_EQ(light->type, Rendering::LightType::Point);
    EXPECT_EQ(n2reach::g_events, (std::vector<std::string>{"callback over"}));
    _scene->ProcessAttachQueue();
    ASSERT_GE(n2reach::g_events.size(), 2u);
    EXPECT_NE(std::ranges::find(n2reach::g_events, "attach Lamp"), n2reach::g_events.end()) << "with the next attach pass";
}

TEST_F(PluginReachTest, ReadsAndSetsTheEnginesFieldsByTheirKinds)
{
    _object->AddComponent<Rendering::Light>();
    _object->AddComponent<Rendering::MeshRenderer>();
    _object->AddComponent<Physics::Joint>();
    _object->AddComponent<Physics2D::PolygonCollider2D>();
    _object->AddComponent<Physics::CharacterController>();
    const std::string cube = Rendering::Mesh::GetBuiltinUUID(Rendering::BuiltinMesh::Cube).ToString();

    Run([&cube](const n2::Object &self)
    {
        const n2::ComponentRef light = self.FindComponent("Light");
        light.Set("range", 12.0f);
        EXPECT_EQ(light.Get<double>("range"), 12.0);
        light.Set("color", n2::Color{0.25, 0.5, 1.0, 1.0});
        const auto color = light.Get<n2::Color>("color");
        EXPECT_EQ(color.r, 0.25);
        EXPECT_EQ(color.g, 0.5);
        light.Set("direction", n2::Vector3{0.0, -1.0, 0.0});
        EXPECT_EQ(light.Get<n2::Vector3>("direction"), (n2::Vector3{0.0, -1.0, 0.0}));
        light.Set("innerConeAngle", 500.0);
        EXPECT_EQ(light.Get<double>("innerConeAngle"), 180.0) << "clamped to its range, as in the inspector";
        light.Set("type", std::string("Spot"));
        EXPECT_EQ(light.Get<std::string>("type"), "Spot");
        EXPECT_EQ(CodeOf([&] { light.Set("type", std::string("Lava")); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { light.Set("range", std::numeric_limits<double>::infinity()); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { light.Set("range", 1e300); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { light.Set("range", true); }), N2_BAD_VALUE) << "of another kind";
        EXPECT_EQ(CodeOf([&] { static_cast<void>(light.Get<double>("glow")); }), N2_NO_FIELD);
        EXPECT_EQ(light.Get<double>("range"), 12.0);

        // An asset: by its UUID, empty for none
        const n2::ComponentRef mesh = self.FindComponent("MeshRenderer");
        mesh.Set("mesh", cube);
        EXPECT_EQ(mesh.Get<std::string>("_mesh"), cube) << "with or without its underscore";
        EXPECT_EQ(CodeOf([&] { mesh.Set("mesh", std::string("res://no/such.glb")); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { mesh.Set("mesh", std::string("cube")); }), N2_BAD_VALUE);
        EXPECT_EQ(mesh.Get<std::string>("mesh"), cube);

        // An object
        const n2::ComponentRef joint = self.FindComponent("Joint");
        EXPECT_FALSE(joint.GetObjectField("connectedBody"));
        const n2::Object other = self.CreateInScene("Other");
        joint.SetObjectField("connectedBody", other);
        EXPECT_EQ(joint.GetObjectField("connectedBody"), other);
        EXPECT_EQ(CodeOf([&] { joint.SetObjectField("anchor", other); }), N2_BAD_VALUE);
        joint.SetObjectField("connectedBody", {});
        EXPECT_FALSE(joint.GetObjectField("connectedBody"));

        // Anything else, as the scene's JSON
        const n2::ComponentRef polygon = self.FindComponent("PolygonCollider2D");
        polygon.Set("vertices", std::string(R"([{"x":0,"y":0},{"x":2,"y":0},{"x":0,"y":2}])"));
        const auto vertices = nlohmann::json::parse(polygon.Get<std::string>("vertices"));
        ASSERT_EQ(vertices.size(), 3u);
        EXPECT_EQ(vertices.at(1).at("x"), 2.0);
        EXPECT_EQ(CodeOf([&] { polygon.Set("vertices", std::string("[{")); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { polygon.Set("vertices", std::string("3")); }), N2_BAD_VALUE);

        const n2::ComponentRef walker = self.FindComponent("CharacterController");
        EXPECT_EQ(CodeOf([&] { walker.Set("netPosition", n2::Vector3{1.0, 0.0, 0.0}); }), N2_BAD_VALUE) << "read-only";
    });
    EXPECT_EQ(_object->GetComponent<Physics2D::PolygonCollider2D>()->GetVertices().size(), 3u);
}

TEST_F(PluginReachTest, AComponentsActiveFlagIsSetWhenTheCallbackIsOver)
{
    const GameObject::Ptr other = GameObject::Create("Other");
    _scene->AddRootGameObject(other);
    Component *const probe = AddProbe(*other);
    _scene->ProcessAttachQueue();
    n2reach::g_events.clear();
    Run([](const n2::Object &self)
    {
        const n2::ComponentRef target = self.FindInScene("Other").FindComponent("n2reach.Probe");
        EXPECT_TRUE(target.IsActive());
        target.SetActive(false);
        EXPECT_TRUE(target.IsActive()) << "not yet";
        n2reach::g_events.emplace_back("callback over");
    });
    EXPECT_FALSE(probe->IsActiveSelf());
    EXPECT_EQ(n2reach::g_events, std::vector<std::string>{"callback over"}) << "OnDisable is for the object's flag";

    // Removed before the change is made: nothing is touched
    Run([&](const n2::Object &self)
    {
        self.FindInScene("Other").FindComponent("n2reach.Probe").SetActive(true);
        ASSERT_TRUE(other->RemoveComponent(probe));
    });
}

TEST_F(PluginReachTest, NothingWorksOutsideACallback)
{
    const n2_world &world = Plugins::World();
    n2_object object = Plugins::HandleOf(*_object);
    ASSERT_NE(object, 0u);
    n2_component_handle component = 0;
    std::uint32_t number = 0;
    std::int32_t flag = 0;
    double xyz[3] = {1.0, 1.0, 1.0};
    n2_query query{};
    n2_action action{};
    EXPECT_EQ(world.create_object(nullptr, object, 0, "x", &object), N2_NOT_NOW);
    EXPECT_EQ(world.instantiate_prefab(nullptr, object, 0, "res://x.prefab", nullptr, nullptr, &object), N2_NOT_NOW);
    EXPECT_EQ(world.set_parent(nullptr, object, 0, 1), N2_NOT_NOW);
    EXPECT_EQ(world.set_name(nullptr, object, "x"), N2_NOT_NOW);
    EXPECT_EQ(world.set_tag(nullptr, object, "x"), N2_NOT_NOW);
    EXPECT_EQ(world.get_layer(nullptr, object, &flag), N2_NOT_NOW);
    EXPECT_EQ(world.set_layer(nullptr, object, 1, 0), N2_NOT_NOW);
    EXPECT_EQ(world.add_component(nullptr, object, "Light", &component), N2_NOT_NOW);
    EXPECT_EQ(world.get_component_at(nullptr, object, 0, &component), N2_NOT_NOW);
    EXPECT_EQ(world.get_component_type(nullptr, 1, nullptr, 0, &number), N2_NOT_NOW);
    EXPECT_EQ(world.get_component_object(nullptr, 1, &object), N2_NOT_NOW);
    EXPECT_EQ(world.get_component_active(nullptr, 1, &flag), N2_NOT_NOW);
    EXPECT_EQ(world.set_component_active(nullptr, 1, 0), N2_NOT_NOW);
    EXPECT_EQ(world.get_field_option(nullptr, 1, "x", 0, nullptr, 0, &number), N2_NOT_NOW);
    EXPECT_EQ(world.push_body(nullptr, object, N2_PHYSICS_3D, N2_PUSH_FORCE, xyz), N2_NOT_NOW);
    EXPECT_EQ(world.get_velocity(nullptr, object, N2_PHYSICS_3D, xyz, nullptr), N2_NOT_NOW);
    EXPECT_EQ(world.set_velocity(nullptr, object, N2_PHYSICS_3D, xyz, nullptr), N2_NOT_NOW);
    EXPECT_EQ(world.cast(nullptr, &query, nullptr, 0, &number), N2_NOT_NOW);
    EXPECT_EQ(world.overlap(nullptr, &query, nullptr, 0, &number), N2_NOT_NOW);
    EXPECT_EQ(world.get_layer_mask(nullptr, "Default", &number), N2_NOT_NOW);
    EXPECT_EQ(world.get_action(nullptr, nullptr, "x", &action), N2_NOT_NOW);
    EXPECT_EQ(_object->GetName(), "Holder");
    EXPECT_EQ(_object->GetComponentCount(), 1u);
}

// ----- physics without a world, and what a query refuses -----

TEST_F(PluginReachTest, RefusesQueriesItDoesNotOfferAndABodyThatIsNotThere)
{
    Run([](const n2::Object &self)
    {
        EXPECT_EQ(CodeOf([&] { self.AddForce({1.0, 0.0, 0.0}); }), N2_NO_BODY);
        EXPECT_EQ(CodeOf([&] { static_cast<void>(self.Velocity2D()); }), N2_NO_BODY);

        const n2_world &world = *n2::detail::world;
        std::uint32_t found = 0;
        n2_hit hit{};
        const auto code = [&](const auto &change, const bool overlap = false)
        {
            n2_query query = n2::detail::MakeQuery(N2_PHYSICS_3D, N2_SHAPE_RAY, {});
            query.direction[0] = 1.0;
            query.radius = 1.0;
            change(query);
            return overlap ? world.overlap(world.context, &query, &hit, 1, &found)
                           : world.cast(world.context, &query, &hit, 1, &found);
        };
        EXPECT_EQ(code([](n2_query &) {}), N2_OK);
        EXPECT_EQ(found, 0u);
        EXPECT_EQ(code([](n2_query &query) { query.struct_size = 8; }), N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &query) { query.hit_size = 8; }), N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &query) { query.dimensions = 4; }), N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &query) { query.flags = 64; }), N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &query) { query.max_distance = -1.0; }), N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &query) { query.origin[2] = std::nan(""); }), N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &query) { query.shape = N2_SHAPE_BOX; }), N2_BAD_VALUE) << "no 3D box cast";
        EXPECT_EQ(code([](n2_query &query)
                       {
                           query.shape = N2_SHAPE_SPHERE;
                           query.flags = N2_QUERY_ALL;
                       }),
                  N2_BAD_VALUE)
            << "only a ray finds them all";
        EXPECT_EQ(code([](n2_query &query)
                       {
                           query.shape = N2_SHAPE_SPHERE;
                           query.flags = N2_QUERY_IGNORE_TRIGGERS;
                       }),
                  N2_BAD_VALUE);
        EXPECT_EQ(code([](n2_query &) {}, true), N2_BAD_VALUE) << "a ray overlaps nothing";
        EXPECT_EQ(code([](n2_query &query)
                       {
                           query.dimensions = N2_PHYSICS_2D;
                           query.shape = N2_SHAPE_CAPSULE;
                       },
                       true),
                  N2_BAD_VALUE);
        EXPECT_EQ(world.cast(world.context, nullptr, &hit, 1, &found), N2_BAD_VALUE);

        EXPECT_EQ(n2::LayerMask({"Default", "Water"}), Layers::MaskOf(Layers::Default) | Layers::MaskOf(Layers::Water));
        EXPECT_EQ(CodeOf([] { static_cast<void>(n2::LayerMask({"No such layer"})); }), N2_BAD_VALUE);
    });
}

#ifdef N2_PHYSICS_TEST_BACKENDS

namespace N2PhysicsTests
{
    template <typename Tag>
    class PluginPhysicsReachTest : public PhysicsCoreFixture<Tag>
    {
    protected:
        static void SetUpTestSuite()
        {
            PhysicsCoreFixture<Tag>::SetUpTestSuite();
            LoadReach();
        }

        void SetUp() override
        {
            PhysicsCoreFixture<Tag>::SetUp();
            Layers::ResetToDefaults();
            _holder = this->Spawn("Holder", Vector3(0.0f, 100.0f, 0.0f));
            _probe = AddProbe(*_holder);
            this->Step();
        }

        void Run(const n2reach::Script &script) { RunOnce(*_probe, script); }

        GameObject::Ptr _holder;
        Component *_probe = nullptr;
    };

    TYPED_TEST_SUITE(PluginPhysicsReachTest, AllBackends, BackendNames);

    TYPED_TEST(PluginPhysicsReachTest, MakesABallAndPushesIt)
    {
        n2::Object ball;
        this->Run([&ball](const n2::Object &self)
        {
            ball = self.CreateInScene("Ball");
            ball.AddComponent("SphereCollider").Set("radius", 0.25);
            const n2::ComponentRef body = ball.AddComponent("Rigidbody");
            body.Set("mass", 2.0);
            body.Set("gravityEnabled", false);
            ball.AddImpulse({4.0, 0.0, 0.0}); // no body yet: nothing
            ball.SetVelocity({0.0, 3.0, 0.0}); // kept until there is one
            EXPECT_EQ(ball.Velocity(), (n2::Vector3{0.0, 3.0, 0.0}));
        });
        this->Step(1);
        this->Run([&ball](const n2::Object &)
        {
            EXPECT_NEAR(ball.Velocity().x, 0.0, 1e-6);
            EXPECT_NEAR(ball.Velocity().y, 3.0, 0.05);
            ball.SetVelocity({0.0, 0.0, 0.0});
            ball.AddImpulse({4.0, 0.0, 0.0});
        });
        this->Step(1);
        this->Run([&ball](const n2::Object &)
        {
            EXPECT_NEAR(ball.Velocity().x, 2.0, 0.05) << "an impulse of 4 on a mass of 2";
            // Of a body that is in the world: the change reaches it
            ball.FindComponent("Rigidbody").Set("mass", 8.0);
            ball.SetVelocity({0.0, 0.0, 0.0});
        });
        this->Step(1);
        this->Run([&ball](const n2::Object &) { ball.AddImpulse({0.0, 4.0, 0.0}); });
        this->Step(1);
        this->Run([&ball](const n2::Object &)
        {
            EXPECT_NEAR(ball.Velocity().y, 0.5, 0.05) << "the same impulse on a mass of 8";
            ball.SetVelocity({0.0, 0.0, 3.0});
            ball.SetAngularVelocity({0.0, 1.0, 0.0});
        });
        this->Step(1);
        this->Run([&ball](const n2::Object &)
        {
            EXPECT_NEAR(ball.Velocity().z, 3.0, 0.1);
            EXPECT_NEAR(ball.AngularVelocity().y, 1.0, 0.1);
            EXPECT_EQ(CodeOf([&] { ball.AddTorque2D(1.0); }), N2_NO_BODY) << "it has no 2D body";
            // Kinematic: a body of another type is made, which nothing pushes
            ball.FindComponent("Rigidbody").Set("bodyType", std::string("Kinematic"));
        });
        const double before = this->_scene->FindGameObject("Ball")->GetPositionable()->GetPosition().z;
        this->Step(10);
        EXPECT_NEAR(this->_scene->FindGameObject("Ball")->GetPositionable()->GetPosition().z, before, 1e-3);
        EXPECT_EQ(this->_scene->FindGameObject("Ball")->template GetComponent<Rigidbody>()->GetBodyType(),
                  BodyType::Kinematic);
    }

    TYPED_TEST(PluginPhysicsReachTest, FindsWhatARayAndAShapeTouch)
    {
        const auto place = [this](const std::string &name, const float x, const bool trigger = false)
        {
            const auto box = this->Spawn(name, Vector3(x, 0.0f, 0.0f));
            auto *collider = box->template AddComponent<BoxCollider>();
            collider->SetSize(Vector3(1.0f, 1.0f, 1.0f));
            collider->SetIsTrigger(trigger);
            return box;
        };
        place("Far", 6.0f)->SetLayer(9);
        place("Zone", 4.0f, true);
        place("Near", 2.0f);
        this->Step(2);

        this->Run([](const n2::Object &self)
        {
            const n2::Vector3 start{0.0, 0.0, 0.0};
            const n2::Vector3 along{10.0, 0.0, 0.0}; // not of length 1
            const std::optional<n2::Hit> hit = n2::Raycast(start, along);
            ASSERT_TRUE(hit);
            EXPECT_EQ(hit->object.Name(), "Near");
            EXPECT_EQ(hit->collider, hit->object.FindComponent("BoxCollider"));
            EXPECT_NEAR(hit->distance, 1.5, 0.01);
            EXPECT_NEAR(hit->point.x, 1.5, 0.01);
            EXPECT_NEAR(hit->normal.x, -1.0, 0.01);
            EXPECT_FALSE(n2::Raycast(start, along, {.maxDistance = 1.0}));
            EXPECT_FALSE(n2::Raycast(start, {0.0, 1.0, 0.0}, {.maxDistance = 50.0}));
            EXPECT_FALSE(n2::Raycast(start, {})) << "no direction";

            EXPECT_EQ(NamesOf(n2::RaycastAll(start, along)), "Near Zone Far");
            EXPECT_EQ(NamesOf(n2::RaycastAll(start, along, {.ignoreTriggers = true})), "Near Far");
            EXPECT_EQ(NamesOf(n2::RaycastAll(start, along, {.layers = 1u << 9})), "Far");

            // Room for one of three
            n2_query query = n2::detail::Along(N2_PHYSICS_3D, N2_SHAPE_RAY, start, along, {});
            query.flags = N2_QUERY_ALL;
            n2_hit hits[2]{};
            std::uint32_t found = 0;
            const n2_world &world = *n2::detail::world;
            EXPECT_EQ(world.cast(world.context, &query, hits, 1, &found), N2_OK);
            EXPECT_EQ(found, 3u);
            EXPECT_EQ(n2::Object(hits[0].object).Name(), "Near");
            EXPECT_EQ(hits[1].object, 0u) << "not written";

            const auto sphere = n2::SphereCast({0.0, 0.9, 0.0}, 0.5, along);
            ASSERT_TRUE(sphere);
            EXPECT_EQ(sphere->object.Name(), "Near") << "a ray at that height passes over it";
            EXPECT_FALSE(n2::Raycast({0.0, 0.9, 0.0}, along));
            const auto capsule = n2::CapsuleCast({0.0, 0.9, 0.0}, {0.0, 2.0, 0.0}, 0.5, along, {.layers = 1u << 9});
            ASSERT_TRUE(capsule);
            EXPECT_EQ(capsule->object.Name(), "Far");

            EXPECT_EQ(n2::OverlapSphere({3.0, 0.0, 0.0}, 0.75).size(), 2u);
            EXPECT_EQ(NamesOf(n2::OverlapSphere({3.0, 0.0, 0.0}, 0.75, {.ignoreTriggers = true})), "Near");
            EXPECT_EQ(n2::OverlapBox({4.0, 0.0, 0.0}, {2.0, 0.1, 0.1}).size(), 3u);
            EXPECT_TRUE(n2::OverlapBox({4.0, 0.0, 0.0}, {2.0, 0.1, 0.1}, {0.0, 0.0, std::sqrt(0.5), std::sqrt(0.5)})
                            .size() == 1u)
                << "turned upright";
            EXPECT_EQ(NamesOf(n2::OverlapCapsule({6.0, 0.0, -3.0}, {6.0, 0.0, 3.0}, 0.2)), "Far");

            // A collider in the world takes a change of its size at once
            hit->collider.Set("halfExtents", n2::Vector3{1.0, 0.5, 0.5});
            static_cast<void>(self);
        });
        this->Step(1);
        this->Run([](const n2::Object &)
        {
            const auto hit = n2::Raycast({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0});
            ASSERT_TRUE(hit);
            EXPECT_NEAR(hit->distance, 1.0, 0.01);
        });
    }
}

#endif

#ifdef N2ENGINE_BOX2D_ENABLED

namespace
{
    class PluginPhysics2DReachTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite() { LoadReach(); }

        void SetUp() override
        {
            Layers::ResetToDefaults();
            Physics2D::Physics2DWorld::SetGravity(Math::Vector2(0.0f, 0.0f));
            SceneManager::AddScene(Scene::Create("PluginPhysics2DReach"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            _scene = SceneManager::GetCurScene();
            _holder = GameObject::Create("Holder");
            _scene->AddRootGameObject(_holder);
            _probe = AddProbe(*_holder);
            Step(1);
        }

        void TearDown() override
        {
            SceneManager::AddScene(Scene::Create("PluginPhysics2DReach_Teardown"), true);
            SceneManager::ProcessAnyPendingSceneChange();
            Physics2D::Physics2DWorld::SetGravity(Math::Vector2(0.0f, -9.81f));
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

        void Run(const n2reach::Script &script) { RunOnce(*_probe, script); }

        Scene *_scene = nullptr;
        GameObject::Ptr _holder;
        Component *_probe = nullptr;
    };
}

TEST_F(PluginPhysics2DReachTest, PushesABodyAndFindsColliders)
{
    n2::Object crate;
    Run([&crate](const n2::Object &self)
    {
        crate = self.CreateInScene("Crate");
        crate.AddComponent("BoxCollider2D");
        const n2::ComponentRef body = crate.AddComponent("Rigidbody2D");
        body.Set("useAutoMass", false);
        body.Set("mass", 2.0);
        crate.SetVelocity2D({1.0, 0.0});

        const n2::Object wall = self.CreateInScene("Wall");
        wall.SetPosition({0.0, 5.0, 0.0});
        wall.AddComponent("BoxCollider2D").Set("halfExtents", n2::Vector2{4.0, 0.5});
    });
    Step(1);
    Run([&crate](const n2::Object &)
    {
        EXPECT_NEAR(crate.Velocity2D().x, 1.0, 0.01) << "set before the body was made";
        crate.SetVelocity2D({0.0, 0.0});
        crate.AddImpulse2D({4.0, 0.0});
    });
    Step(1);
    Run([&crate](const n2::Object &)
    {
        EXPECT_NEAR(crate.Velocity2D().x, 2.0, 0.05);
        crate.FindComponent("Rigidbody2D").Set("mass", 8.0); // of a body in the world
        crate.SetVelocity2D({0.0, 0.0});
        crate.AddImpulse2D({4.0, 0.0});
        crate.SetAngularVelocity2D(1.5);
    });
    Step(1);
    Run([&crate](const n2::Object &self)
    {
        EXPECT_NEAR(crate.Velocity2D().x, 0.5, 0.05);
        EXPECT_NEAR(crate.AngularVelocity2D(), 1.5, 0.05);
        crate.AddTorque2D(1.0);
        crate.AddAngularImpulse2D(-1.0);
        EXPECT_EQ(CodeOf([&] { crate.AddForce({1.0, 0.0, 0.0}); }), N2_NO_BODY) << "it has no 3D body";

        const auto up = n2::Raycast2D({-3.0, 0.0}, {0.0, 2.0});
        ASSERT_TRUE(up);
        EXPECT_EQ(up->object, self.FindInScene("Wall"));
        EXPECT_NEAR(up->distance, 4.5, 0.02);
        EXPECT_NEAR(up->normal.y, -1.0, 0.01);
        EXPECT_EQ(n2::RaycastAll2D({-3.0, 0.0}, {0.0, 1.0}).size(), 1u);
        EXPECT_FALSE(n2::Raycast2D({-6.0, 0.0}, {0.0, 1.0}));
        EXPECT_TRUE(n2::CircleCast2D({-4.4, 0.0}, 0.6, {0.0, 1.0})) << "wider than the ray";
        EXPECT_TRUE(n2::BoxCast2D({-4.4, 0.0}, {0.6, 0.1}, 0.0, {0.0, 1.0}));
        EXPECT_EQ(NamesOf(n2::OverlapCircle2D({0.0, 5.0}, 0.2)), "Wall");
        EXPECT_EQ(NamesOf(n2::OverlapBox2D({-4.5, 5.0}, {0.6, 0.1})), "Wall");
        EXPECT_TRUE(n2::OverlapBox2D({-4.5, 5.0}, {0.6, 0.1}, 1.5707963).empty()) << "turned upright";
    });
}

#endif

// ----- input -----

namespace
{
    /// A binding with a value the test sets
    class SetBinding final : public Input::InputBinding
    {
    public:
        explicit SetBinding(const Input::InputValue *value)
            : InputBinding(static_cast<Input::InputDevice *>(nullptr)), _value(value) {}
        Input::InputValue getValue() override { return *_value; }
        [[nodiscard]] Input::BindingType GetType() const override { return Input::BindingType::KeyboardButton; }
        [[nodiscard]] nlohmann::json Serialize() const override { return nlohmann::json::object(); }

    private:
        const Input::InputValue *_value;
    };

    /// The world reads this input until it ends
    struct InputForTest
    {
        explicit InputForTest(Input::InputSystem &input) { Plugins::SetInputForTesting(&input); }
        InputForTest(const InputForTest &) = delete;
        InputForTest &operator=(const InputForTest &) = delete;
        ~InputForTest() { Plugins::SetInputForTesting(nullptr); }
    };
}

TEST_F(PluginReachTest, ReadsNamedActions)
{
    Input::InputValue fire = false;
    Input::InputValue move = Math::Vector2(0.0f, 0.0f);
    Window window;
    Input::InputSystem input{window};
    input.MakeActionMap("Play", [&](Input::ActionMap *map)
    {
        map->MakeInputAction("Fire", [&](Input::InputAction *action)
                             { action->AddBinding(std::make_unique<SetBinding>(&fire)); });
        map->MakeInputAction("Move", [&](Input::InputAction *action)
                             { action->AddBinding(std::make_unique<SetBinding>(&move)); });
    });
    input.MakeActionMap("Menu", [](Input::ActionMap *map) { map->MakeInputAction("Accept", [](Input::InputAction *) {}); });
    ASSERT_NE(input.LoadActionMap("Play"), nullptr);
    const InputForTest scope(input);

    input.Update();
    Run([](const n2::Object &)
    {
        const n2::InputState state = n2::Input("Fire");
        EXPECT_TRUE(state.exists);
        EXPECT_FALSE(state.started || state.active || state.ended);
        EXPECT_FALSE(n2::Input("Jump").exists);
        EXPECT_FALSE(n2::Input("Accept").exists) << "of a map that is not the current one";
        EXPECT_TRUE(n2::Input("Accept", "Menu").exists);
        EXPECT_FALSE(n2::Input("Accept", "Map").exists);
        const n2_world &world = *n2::detail::world;
        n2_action action{};
        EXPECT_EQ(world.get_action(world.context, nullptr, "Fire", &action), N2_BAD_VALUE) << "no struct_size";
        action.struct_size = sizeof(n2_action);
        EXPECT_EQ(world.get_action(world.context, nullptr, "Jump", &action), N2_NO_ACTION);
        EXPECT_EQ(world.get_action(world.context, nullptr, nullptr, &action), N2_BAD_VALUE);
    });

    fire = true;
    move = Math::Vector2(0.6f, -0.8f);
    input.Update();
    Run([](const n2::Object &)
    {
        const n2::InputState state = n2::Input("Fire");
        EXPECT_TRUE(state.started && state.active);
        EXPECT_EQ(state.value, 1.0);
        const n2::InputState stick = n2::Input("Move");
        EXPECT_NEAR(stick.direction.x, 0.6, 1e-6);
        EXPECT_NEAR(stick.direction.y, -0.8, 1e-6);
        EXPECT_NEAR(stick.value, 1.0, 1e-6);
    });
    input.Update();
    Run([](const n2::Object &)
    {
        const n2::InputState state = n2::Input("Fire");
        EXPECT_FALSE(state.started) << "only the first frame";
        EXPECT_TRUE(state.active);
    });
    fire = false;
    input.Update();
    Run([](const n2::Object &)
    {
        const n2::InputState state = n2::Input("Fire");
        EXPECT_TRUE(state.ended);
        EXPECT_FALSE(state.active);
        EXPECT_EQ(state.value, 0.0);
    });
    input.Update();
    Run([](const n2::Object &) { EXPECT_FALSE(n2::Input("Fire").ended) << "only the one frame"; });
}

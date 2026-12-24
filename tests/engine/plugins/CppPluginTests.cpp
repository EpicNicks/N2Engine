// Components written as C++ classes with plugins/include/n2plugin.hpp (issue #563; docs/scripting-lua.html#native-cpp):
// a class with a field of every kind, written here, and samples/native-plugin-cpp linked in, so these run on every
// platform. Where libraries load, the sample as a library too.

#define N2_PLUGIN_STATIC 1
#include "../../../samples/native-plugin-cpp/src/sample.cpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/Window.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/input/ActionMap.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics/SphereCollider.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
using nlohmann::json;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;

namespace cppkinds
{
    std::vector<std::string> g_events;
    int g_alive = 0;

    enum class Act
    {
        Nothing,
        Change,
        Throw,
        TooLong,
        ReadGone,
        ReadSample,
    };
    Act g_act = Act::Nothing;

    enum class Mode : std::uint8_t
    {
        Slow,
        Fast,
    };

    struct WithRatio : n2::Component
    {
        float ratio = 0.1f; // a base class's member is a field too
    };

    struct Every final : WithRatio
    {
        static constexpr const char *Name = "Every";
        static constexpr bool Singleton = true;

        bool flag = true;
        std::uint8_t small = 7;
        std::int64_t big = -5;
        std::string name = "first";
        n2::Vector2 two{1.0, 2.0};
        n2::Vector3 three;
        n2::Vector4 four;
        n2::Quaternion turn;
        n2::Color tint;
        Mode mode = Mode::Fast;

        Every() { ++g_alive; }
        ~Every() { --g_alive; }

        static void Describe(n2::Fields<Every> &fields)
        {
            fields.Add("ratio", &Every::ratio);
            fields.Add("flag", &Every::flag);
            fields.Add("small", &Every::small).Range(0.0, 200.0).Replicated();
            fields.Add("big", &Every::big);
            fields.Add("name", &Every::name).Capacity(16).Tooltip("A short name");
            fields.Add("two", &Every::two);
            fields.Add("three", &Every::three);
            fields.Add("four", &Every::four);
            fields.Add("turn", &Every::turn);
            fields.Add("tint", &Every::tint);
            fields.Add("mode", &Every::mode).Options({"Slow", "Fast"});
        }

        void OnAttach() { g_events.emplace_back("attach " + Self().Name()); }
        void OnEnable() { g_events.emplace_back("enable"); }
        void OnDisable() { g_events.emplace_back("disable"); }
        void OnDestroy() { g_events.emplace_back("destroy"); }

        void OnUpdate(double)
        {
            switch (g_act)
            {
            case Act::Nothing:
                break;
            case Act::Change:
                flag = false;
                big += 1;
                name = "second";
                three = n2::Vector3{1.0, 2.0, 3.0} * 2.0;
                tint.a = 0.5;
                mode = Mode::Slow;
                break;
            case Act::Throw:
                big = 100;
                throw std::runtime_error("told to");
            case Act::TooLong:
                name = std::string(17, 'x');
                big = 11;
                break;
            case Act::ReadGone:
                try
                {
                    static_cast<void>(n2::Object(0).Name());
                }
                catch (const n2::Error &error)
                {
                    big = error.Code();
                }
                break;
            case Act::ReadSample:
            {
                const n2::ComponentRef dice = Self().FindComponent("n2samplecpp.Dice");
                dice.Set("sides", 1000); // clamped to its range
                big = dice.Get<std::int64_t>("sides");
                const n2::ComponentRef follower = Self().FindComponent("n2samplecpp.Follower");
                follower.Set("target", std::string("Someone"));
                name = follower.Get<std::string>("target");
                break;
            }
            }
        }
    };

    int Init(const n2_host *host, n2_plugin_info *info, char *error, const std::uint32_t capacity)
    {
        return n2::RegisterPlugin(host, info, error, capacity, "cppkinds", "1.0",
                                  [](n2::Plugin &plugin) { plugin.Add<Every>(); });
    }

    int Refuses(const n2_host *host, n2_plugin_info *info, char *error, const std::uint32_t capacity)
    {
        return n2::RegisterPlugin(host, info, error, capacity, "cpprefuses", nullptr,
                                  [](n2::Plugin &) { throw std::runtime_error("not today"); });
    }
}

namespace
{
    using cppkinds::Act;
    using cppkinds::g_act;

    PluginComponent *Add(GameObject &object, const std::string &typeName)
    {
        auto *added = object.AddComponent(ComponentRegistry::Instance().Create(typeName, object));
        return dynamic_cast<PluginComponent *>(added);
    }

    GameObject::Ptr Positioned(const std::string &name, const Math::Vector3 &position)
    {
        GameObject::Ptr object = GameObject::Create(name);
        object->CreatePositionable();
        object->GetPositionable()->SetLocalPosition(position);
        return object;
    }

    /// A binding that reads the test's variable
    class HeldButton final : public Input::InputBinding
    {
    public:
        explicit HeldButton(const Input::InputValue *value)
            : InputBinding(static_cast<Input::InputDevice *>(nullptr)), _value(value) {}
        Input::InputValue getValue() override { return *_value; }
        [[nodiscard]] Input::BindingType GetType() const override { return Input::BindingType::KeyboardButton; }
        [[nodiscard]] json Serialize() const override { return json::object(); }

    private:
        const Input::InputValue *_value;
    };

    class CppPluginTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            for (const auto init : {&n2_plugin_init_n2samplecpp, &cppkinds::Init})
            {
                const auto loaded = PluginRegistry::Instance().Register(init);
                ASSERT_TRUE(loaded.has_value()) << loaded.error();
            }
        }

        // The sample has instance state, which a later rollback test of the process would find in the registry
        static void TearDownTestSuite()
        {
            PluginRegistry::Instance().ForgetForTesting("n2samplecpp");
            PluginRegistry::Instance().ForgetForTesting("cppkinds");
        }

        void SetUp() override
        {
            cppkinds::g_events.clear();
            g_act = Act::Nothing;
        }
    };
}

TEST_F(CppPluginTest, TheMembersInitialValuesAreTheDefaultsOfTheFields)
{
    EXPECT_TRUE(ComponentRegistry::Instance().IsSingleton("cppkinds.Every"));
    EXPECT_FALSE(ComponentRegistry::Instance().IsSingleton("n2samplecpp.Dice"));

    const GameObject::Ptr object = GameObject::Create("Defaults");
    const PluginComponent *every = Add(*object, "cppkinds.Every");
    ASSERT_NE(every, nullptr);
    const json saved = every->Serialize();
    EXPECT_EQ(saved.at("ratio"), static_cast<double>(0.1f));
    EXPECT_EQ(saved.at("flag"), true);
    EXPECT_EQ(saved.at("small"), 7);
    EXPECT_EQ(saved.at("big"), -5);
    EXPECT_EQ(saved.at("name"), "first");
    EXPECT_EQ(saved.at("two"), (json{{"x", 1.0}, {"y", 2.0}}));
    EXPECT_EQ(saved.at("turn"), (json{{"w", 1.0}, {"x", 0.0}, {"y", 0.0}, {"z", 0.0}}));
    EXPECT_EQ(saved.at("tint"), (json{{"r", 1.0}, {"g", 1.0}, {"b", 1.0}, {"a", 1.0}}));
    EXPECT_EQ(saved.at("mode"), "Fast");
}

TEST_F(CppPluginTest, TheCallbacksAreTheClasssFunctionsAndTheInstanceIsFreed)
{
    const int before = cppkinds::g_alive;
    const GameObject::Ptr object = GameObject::Create("Alive");
    PluginComponent *every = Add(*object, "cppkinds.Every");
    ASSERT_NE(every, nullptr);
    EXPECT_EQ(cppkinds::g_alive, before);
    every->OnAttach();
    EXPECT_EQ(cppkinds::g_alive, before + 1);
    every->OnEnable();
    every->OnLateUpdate(); // the class has none
    every->OnDisable();
    every->OnDestroy();
    EXPECT_EQ(cppkinds::g_events, (std::vector<std::string>{"attach Alive", "enable", "disable", "destroy"}));
    EXPECT_EQ(cppkinds::g_alive, before);
}

TEST_F(CppPluginTest, AChangedMemberIsWrittenBackAndAnUntouchedOneKeepsTheFieldsValue)
{
    const GameObject::Ptr object = GameObject::Create("Written");
    PluginComponent *every = Add(*object, "cppkinds.Every");
    ASSERT_NE(every, nullptr);
    // More than the members can hold: a double in a float, and a loaded value past a byte
    json data = every->Serialize();
    data["ratio"] = 0.1;
    data["small"] = 1000;
    every->Deserialize(data);
    every->OnAttach();
    g_act = Act::Change;
    every->OnUpdate();

    const json saved = every->Serialize();
    EXPECT_EQ(saved.at("ratio"), 0.1);
    EXPECT_EQ(saved.at("small"), 1000);
    EXPECT_EQ(saved.at("flag"), false);
    EXPECT_EQ(saved.at("big"), -4);
    EXPECT_EQ(saved.at("name"), "second");
    EXPECT_EQ(saved.at("three"), (json{{"x", 2.0}, {"y", 4.0}, {"z", 6.0}}));
    EXPECT_EQ(saved.at("tint").at("a"), 0.5);
    EXPECT_EQ(saved.at("mode"), "Slow");
    every->OnDestroy();
}

TEST_F(CppPluginTest, AnExceptionIsTheCallbacksFailureAndATooLongTextIsDroppedAlone)
{
    const GameObject::Ptr object = GameObject::Create("Failing");
    PluginComponent *every = Add(*object, "cppkinds.Every");
    ASSERT_NE(every, nullptr);
    every->OnAttach();
    g_act = Act::Throw;
    every->OnUpdate();
    EXPECT_EQ(every->Serialize().at("big"), -5);

    g_act = Act::TooLong;
    every->OnUpdate();
    EXPECT_EQ(every->Serialize().at("name"), "first");
    EXPECT_EQ(every->Serialize().at("big"), 11);

    g_act = Act::ReadGone;
    every->OnUpdate();
    EXPECT_EQ(every->Serialize().at("big"), N2_GONE);
    every->OnDestroy();
}

TEST_F(CppPluginTest, AnExceptionOutOfTheEntryRefusesThePluginWithItsMessage)
{
    const auto loaded = PluginRegistry::Instance().Register(&cppkinds::Refuses);
    ASSERT_FALSE(loaded.has_value());
    EXPECT_NE(loaded.error().find("not today"), std::string::npos) << loaded.error();
}

TEST_F(CppPluginTest, AnotherComponentsFieldsAreReadAndSet)
{
    const GameObject::Ptr object = GameObject::Create("Both");
    PluginComponent *every = Add(*object, "cppkinds.Every");
    const PluginComponent *dice = Add(*object, "n2samplecpp.Dice");
    ASSERT_NE(Add(*object, "n2samplecpp.Follower"), nullptr);
    ASSERT_NE(every, nullptr);
    ASSERT_NE(dice, nullptr);
    every->OnAttach();
    g_act = Act::ReadSample;
    every->OnUpdate();
    EXPECT_EQ(dice->Serialize().at("sides"), 100);
    EXPECT_EQ(every->Serialize().at("big"), 100);
    EXPECT_EQ(every->Serialize().at("name"), "Someone");
    every->OnDestroy();
}

TEST_F(CppPluginTest, TheSamplesFollowerMovesToItsTargetAndFindsTheNextOne)
{
    const std::unique_ptr<Scene> scene = Scene::Create("cpp-plugin-follower");
    const GameObject::Ptr object = Positioned("Follower", {0.0f, 0.0f, 0.0f});
    GameObject::Ptr player = Positioned("Player", {1000.0f, 0.0f, 0.0f});
    scene->AddRootGameObject(object);
    scene->AddRootGameObject(player);
    PluginComponent *follower = Add(*object, "n2samplecpp.Follower");
    ASSERT_NE(follower, nullptr);
    follower->SetEditorFields({{"speed", 100.0}}, nullptr);
    follower->OnAttach();
    follower->OnUpdate();
    EXPECT_EQ(follower->Serialize().at("state"), "Following");
    EXPECT_FLOAT_EQ(object->GetPositionable()->GetLocalPosition().x,
                    static_cast<float>(100.0 * static_cast<double>(Time::GetDeltaTime())));

    player->Destroy();
    scene->ProcessDestroyed();
    player.reset();
    follower->OnUpdate();
    EXPECT_EQ(follower->Serialize().at("state"), "Searching");

    const GameObject::Ptr next = Positioned("Player", object->GetPositionable()->GetLocalPosition());
    scene->AddRootGameObject(next);
    follower->OnUpdate();
    EXPECT_EQ(follower->Serialize().at("state"), "Arrived");
    follower->OnDestroy();
}

TEST_F(CppPluginTest, TheSamplesSystemTurnsACrowd)
{
    const std::unique_ptr<Scene> scene = Scene::Create("Flock");
    const auto object = GameObject::Create("Flock");
    auto *crowd = object->AddComponent<Rendering::Crowd>();
    crowd->SetStartCount(500);
    crowd->SetVelocity({2.0f, 0.0f, 0.0f});
    crowd->SetComponents("n2samplecpp.Circling");
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    ECS::Entities &store = scene->GetOrCreateEntities();
    // A quarter turn, at one radian a second
    store.Run(ECS::SystemStage::Fixed, 1.57079633f, Jobs::WorkerPool::Shared());
    const std::array types{ECS::IdOf<ECS::Velocity>(), ECS::ComponentTypes::Find("n2samplecpp.Circling")};
    ASSERT_EQ(store.CountWith(types), 500u);
    for (const ECS::ChunkView &chunk : store.Chunks(types))
    {
        for (const ECS::Velocity &velocity : chunk.Read<ECS::Velocity>())
        {
            EXPECT_NEAR(velocity.x, 0.0f, 1e-5f);
            EXPECT_NEAR(velocity.z, -2.0f, 1e-5f);
        }
    }
}

TEST_F(CppPluginTest, TheSamplesLauncherFiresABallWhenItsActionBegins)
{
    const std::unique_ptr<Scene> scene = Scene::Create("cpp-plugin-launcher");
    const GameObject::Ptr object = Positioned("Launcher", {0.0f, 2.0f, 0.0f});
    scene->AddRootGameObject(object);
    PluginComponent *launcher = Add(*object, "n2samplecpp.Launcher");
    ASSERT_NE(launcher, nullptr);
    launcher->SetEditorFields({{"direction", {{"x", 0.0}, {"y", 0.0}, {"z", 4.0}}}, {"speed", 20.0}}, nullptr);
    scene->ProcessAttachQueue();

    Input::InputValue pressed = false;
    Window window;
    Input::InputSystem input{window};
    input.MakeActionMap("Play", [&](Input::ActionMap *map)
    {
        map->MakeInputAction("Fire", [&](Input::InputAction *action)
                             { action->AddBinding(std::make_unique<HeldButton>(&pressed)); });
    });
    ASSERT_NE(input.LoadActionMap("Play"), nullptr);
    Plugins::SetInputForTesting(&input);
    for (const bool down : {false, true, true, false})
    {
        pressed = down;
        input.Update();
        launcher->OnUpdate();
    }
    Plugins::SetInputForTesting(nullptr);

    EXPECT_EQ(launcher->Serialize().at("fired"), 1) << "once a press, not every frame it is held";
    const GameObject::Ptr ball = scene->FindGameObject("Ball");
    ASSERT_NE(ball, nullptr);
    EXPECT_EQ(ball->GetPositionable()->GetPosition(), Math::Vector3(0.0f, 2.0f, 0.5f));
    ASSERT_NE(ball->GetComponent<Physics::SphereCollider>(), nullptr);
    const auto *body = ball->GetComponent<Physics::Rigidbody>();
    ASSERT_NE(body, nullptr);
    EXPECT_FLOAT_EQ(body->GetMass(), 0.2f);
    EXPECT_EQ(body->GetVelocity(), Math::Vector3(0.0f, 0.0f, 20.0f)) << "kept for its body";
}

TEST_F(CppPluginTest, TheSamplesDiceRollsTheSameNumbersFromASavedState)
{
    const GameObject::Ptr object = GameObject::Create("Dice");
    PluginComponent *dice = Add(*object, "n2samplecpp.Dice");
    ASSERT_NE(dice, nullptr);
    ASSERT_TRUE(dice->GetType()->HasInstanceState());
    dice->OnAttach();
    dice->SetEditorFields({{"sides", 100}}, nullptr);

    std::vector<std::byte> state;
    const auto saved = Plugins::SaveInstanceState(*dice->GetType(), dice->GetInstance(), state);
    ASSERT_TRUE(saved.has_value()) << saved.error();
    // Little-endian on every platform
    EXPECT_EQ(state, (std::vector<std::byte>{std::byte{0xB9}, std::byte{0x79}, std::byte{0x37}, std::byte{0x9E}}));

    const auto roll = [dice]
    {
        std::array<int, 8> rolls{};
        for (int &one : rolls)
        {
            dice->OnFixedUpdate();
            one = dice->Serialize().at("last").get<int>();
        }
        return rolls;
    };
    const auto first = roll();
    ASSERT_TRUE(Plugins::LoadInstanceState(*dice->GetType(), dice->GetInstance(), state).has_value());
    EXPECT_EQ(roll(), first);

    // Too short, too long, and a value the class refuses
    state.pop_back();
    EXPECT_FALSE(Plugins::LoadInstanceState(*dice->GetType(), dice->GetInstance(), state).has_value());
    state.assign(5, std::byte{1});
    EXPECT_FALSE(Plugins::LoadInstanceState(*dice->GetType(), dice->GetInstance(), state).has_value());
    state.assign(4, std::byte{0});
    EXPECT_FALSE(Plugins::LoadInstanceState(*dice->GetType(), dice->GetInstance(), state).has_value());
    dice->OnDestroy();
}

#ifdef N2_SAMPLE_CPP_PLUGIN_PATH

TEST_F(CppPluginTest, ASharedLibrarysClassRunsAcrossTheBoundary)
{
    const auto loaded = PluginRegistry::Instance().Load(std::filesystem::path(N2_SAMPLE_CPP_PLUGIN_PATH));
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    {
        const GameObject::Ptr object = GameObject::Create("Shared");
        PluginComponent *dice = Add(*object, "n2samplecpp_shared.Dice");
        ASSERT_NE(dice, nullptr);
        dice->OnAttach();
        dice->OnFixedUpdate();
        EXPECT_GE(dice->Serialize().at("last").get<int>(), 1);
        // The exception stays on the plugin's side
        json data = dice->Serialize();
        data["sides"] = 1;
        data["last"] = 0;
        dice->Deserialize(data);
        dice->OnFixedUpdate();
        EXPECT_EQ(dice->Serialize().at("last"), 0);
        dice->OnDestroy();
    }
    PluginRegistry::Instance().ForgetForTesting("n2samplecpp_shared");
}

#endif

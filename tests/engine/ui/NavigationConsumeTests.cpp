#include <gtest/gtest.h>

#include <memory>

#include <math/Vector2.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/input/GamepadSource.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/input/InputConsumer.hpp"
#include "engine/input/InputTypes.hpp"
#include "engine/input/InputValue.hpp"
#include "engine/input/KeySource.hpp"
#include "engine/ui/Button.hpp"
#include "engine/ui/UINavigator.hpp"
#include "engine/ui/UISystem.hpp"

// Issue #478: UI navigation can take the input it uses away from the action maps' bindings while something is selected

using namespace N2Engine;
using namespace N2Engine::UI;
using namespace N2Engine::Input;

namespace
{
    struct KeySourceScope
    {
        explicit KeySourceScope(const KeySource *source) : previous(KeySource::Set(source)) {}
        ~KeySourceScope() { KeySource::Set(previous); }
        const KeySource *previous;
    };

    struct GamepadSourceScope
    {
        explicit GamepadSourceScope(const GamepadSource *source) : previous(GamepadSource::Set(source)) {}
        ~GamepadSourceScope() { GamepadSource::Set(previous); }
        const GamepadSource *previous;
    };

    class NavigationConsumeTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            scene = Scene::Create("NavigationConsume");
            canvas = UISystem::CreateCanvas("Canvas");
            scene->AddRootGameObject(canvas);
            button = UISystem::CreateButton("Button", "Go");
            canvas->AddChild(button, false);
        }

        void TearDown() override { navigator.SetConsumeInput(false); }

        std::unique_ptr<Scene> scene;
        GameObject::Ptr canvas;
        GameObject::Ptr button;
        UINavigator navigator;
    };
}

TEST_F(NavigationConsumeTest, OffByDefaultSoBindingsSeeTheKeys)
{
    InjectedKeys keys;
    KeySourceScope installed(&keys);
    KeyboardButtonBinding space(nullptr, Key::Space);
    keys.SetKey(Key::Space, true);

    EXPECT_FALSE(navigator.IsConsumingInput());
    navigator.SetSelected(button.get());
    EXPECT_TRUE(space.getValue().asBool());
    EXPECT_EQ(InputConsumer::Get(), nullptr);
}

TEST_F(NavigationConsumeTest, ABindingReadsTheNavigationKeysReleasedWhileSomethingIsSelected)
{
    InjectedKeys keys;
    KeySourceScope installed(&keys);
    KeyboardButtonBinding space(nullptr, Key::Space);
    KeyboardButtonBinding escape(nullptr, Key::Escape);
    KeyboardButtonBinding fire(nullptr, Key::F);
    Vector2CompositeBinding move(nullptr, Key::Up, Key::Down, Key::Left, Key::Right);
    Vector2CompositeBinding wasd(nullptr, Key::W, Key::S, Key::A, Key::D);
    for (const Key key : {Key::Space, Key::Escape, Key::F, Key::Up, Key::Right, Key::W, Key::D})
    {
        keys.SetKey(key, true);
    }

    navigator.SetConsumeInput(true);
    EXPECT_TRUE(navigator.IsConsumingInput());
    EXPECT_TRUE(space.getValue().asBool()) << "nothing is selected yet";
    EXPECT_EQ(move.getValue().asVector2(), Math::Vector2(1.0f, 1.0f));

    navigator.SetSelected(button.get());
    EXPECT_FALSE(space.getValue().asBool());
    EXPECT_FALSE(escape.getValue().asBool());
    EXPECT_EQ(move.getValue().asVector2(), Math::Vector2(0.0f, 0.0f));
    EXPECT_TRUE(fire.getValue().asBool()) << "a key navigation does not use";
    EXPECT_EQ(wasd.getValue().asVector2(), Math::Vector2(1.0f, 1.0f)) << "WASD is not navigation";

    // Given back at once when the selection goes, or the handling is turned off
    navigator.SetSelected(nullptr);
    EXPECT_TRUE(space.getValue().asBool());
    navigator.SetSelected(button.get());
    EXPECT_FALSE(space.getValue().asBool());
    navigator.SetEnabled(false);
    EXPECT_TRUE(space.getValue().asBool());
    navigator.SetEnabled(true);
    navigator.SetConsumeInput(false);
    EXPECT_TRUE(space.getValue().asBool());
    EXPECT_EQ(InputConsumer::Get(), nullptr);
}

TEST_F(NavigationConsumeTest, NavigationStillReadsTheKeysItConsumes)
{
    navigator.SetConsumeInput(true);
    navigator.SetSelected(button.get());
    int clicks = 0;
    button->GetComponent<UI::Button>()->AddOnClick([&clicks] { ++clicks; });

    NavigationInput input;
    input.submit = true;
    navigator.Process(*scene, Vector2i{800, 600}, input, 0.016f);
    EXPECT_EQ(clicks, 1);
    EXPECT_TRUE(navigator.WasSubmitPressed());
}

TEST_F(NavigationConsumeTest, GamepadInputsNavigationUsesAreTaken)
{
    InjectedGamepads pads;
    GamepadSourceScope installed(&pads);
    GamepadState state;
    for (const GamepadButton b : {GamepadButton::South, GamepadButton::North, GamepadButton::DpadRight})
    {
        state.buttons[static_cast<std::size_t>(b)] = true;
    }
    state.axes[static_cast<std::size_t>(GamepadAxis::LeftX)] = 1.0f;
    state.axes[static_cast<std::size_t>(GamepadAxis::RightX)] = 1.0f;
    pads.Connect(0, "Pad", state);

    GamepadButtonBinding south(nullptr, GamepadButton::South);
    GamepadButtonBinding north(nullptr, GamepadButton::North);
    GamepadButtonCompositeBinding dpad(nullptr, GamepadButton::DpadUp, GamepadButton::DpadDown,
                                       GamepadButton::DpadLeft, GamepadButton::DpadRight);
    GamepadStickBinding left(nullptr, GamepadAxis::LeftX, GamepadAxis::LeftY);
    GamepadStickBinding right(nullptr, GamepadAxis::RightX, GamepadAxis::RightY);
    AxisBinding leftX(nullptr, GamepadAxis::LeftX);

    navigator.SetConsumeInput(true);
    EXPECT_TRUE(south.getValue().asBool());
    EXPECT_FLOAT_EQ(left.getValue().asVector2().x, 1.0f);

    navigator.SetSelected(button.get());
    EXPECT_FALSE(south.getValue().asBool());
    EXPECT_TRUE(north.getValue().asBool());
    EXPECT_EQ(dpad.getValue().asVector2(), Math::Vector2(0.0f, 0.0f));
    EXPECT_EQ(left.getValue().asVector2(), Math::Vector2(0.0f, 0.0f));
    EXPECT_FLOAT_EQ(leftX.getValue().asFloat(), 0.0f);
    EXPECT_FLOAT_EQ(right.getValue().asVector2().x, 1.0f) << "the right stick is not navigation";
}

TEST_F(NavigationConsumeTest, TheNavigatorLeavesWhenItIsDestroyed)
{
    {
        UINavigator other;
        other.SetConsumeInput(true);
        EXPECT_EQ(InputConsumer::Get(), &other);
    }
    EXPECT_EQ(InputConsumer::Get(), nullptr);

    navigator.SetConsumeInput(true);
    UINavigator second;
    second.SetConsumeInput(true);
    EXPECT_EQ(InputConsumer::Get(), &second);
    navigator.SetConsumeInput(false);
    EXPECT_EQ(InputConsumer::Get(), &second) << "turning one off does not remove another's";
}

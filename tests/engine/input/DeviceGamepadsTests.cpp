// Which of a phone's gamepads holds which slot (issue #606), without a phone
#include <gtest/gtest.h>

#include "engine/input/DeviceGamepads.hpp"

using namespace N2Engine::Input;

namespace
{
    constexpr auto South = static_cast<std::size_t>(GamepadButton::South);
}

TEST(DeviceGamepadsTest, ASlotStaysItsGamepadsUntilThatGoes)
{
    DeviceGamepads gamepads;
    EXPECT_EQ(gamepads.Connect(70, "Xbox", {.vendor = 0x045e, .product = 0x02ea}), 0);
    EXPECT_EQ(gamepads.Connect(-5, "Pro Controller"), 1);
    EXPECT_EQ(gamepads.Connect(70, "Xbox Wireless", {.vendor = 0x045e, .product = 0x0b13}), 0) << "there already";
    EXPECT_EQ(gamepads.Name(0), "Xbox Wireless");
    EXPECT_EQ(gamepads.Identity(0).product, 0x0b13);

    gamepads.Disconnect(70);
    gamepads.Disconnect(12345); // never there
    EXPECT_FALSE(gamepads.IsPresent(0));
    EXPECT_EQ(gamepads.Name(0), "");
    EXPECT_EQ(gamepads.Identity(0), GamepadIdentity{});
    EXPECT_EQ(gamepads.SlotOf(-5), 1) << "the other one did not move";
    EXPECT_EQ(gamepads.Connect(99, "DualSense"), -1) << "no frame has seen the slot empty";
    gamepads.EndFrame();
    EXPECT_EQ(gamepads.Connect(99, "DualSense"), 0);
    EXPECT_EQ(gamepads.DeviceAt(0), 99);
}

TEST(DeviceGamepadsTest, EachHasItsOwnStateAndLeavesNothingPressed)
{
    DeviceGamepads gamepads;
    gamepads.Connect(1, "a");
    gamepads.Connect(2, "b");
    gamepads.EndFrame();
    gamepads.SetButton(2, GamepadButton::South, true);

    GamepadState state;
    ASSERT_TRUE(gamepads.GetState(0, state));
    EXPECT_FALSE(state.Button(GamepadButton::South));
    EXPECT_EQ(state.Axis(GamepadAxis::LeftTrigger), -1.0f) << "at rest until it says otherwise";
    EXPECT_EQ(state.Axis(GamepadAxis::LeftX), 0.0f);
    ASSERT_TRUE(gamepads.GetState(1, state));
    EXPECT_TRUE(state.Button(GamepadButton::South));

    gamepads.Disconnect(2);
    EXPECT_FALSE(gamepads.GetState(1, state));
    gamepads.SetButton(2, GamepadButton::South, true); // too late: it has no slot
    gamepads.EndFrame();
    gamepads.Connect(2, "b");
    gamepads.EndFrame();
    ASSERT_TRUE(gamepads.GetState(1, state));
    EXPECT_FALSE(state.Button(GamepadButton::South)) << "unplugged while held";

    gamepads.SetButton(1, GamepadButton::South, true);
    gamepads.SetAxis(1, GamepadAxis::RightTrigger, 1.0f);
    ASSERT_TRUE(gamepads.GetState(0, state));
    EXPECT_EQ(state.Axis(GamepadAxis::RightTrigger), 1.0f);
    gamepads.ReleaseAll();
    ASSERT_TRUE(gamepads.GetState(0, state));
    EXPECT_FALSE(state.Button(GamepadButton::South));
    EXPECT_EQ(state.Axis(GamepadAxis::RightTrigger), -1.0f);
}

TEST(DeviceGamepadsTest, APressShorterThanAFrameIsSeenOnce)
{
    DeviceGamepads gamepads;
    gamepads.Connect(1, "a");
    gamepads.EndFrame();
    GamepadState state;
    GamepadState whole = DeviceGamepads::AtRest();
    for (const bool atOnce : {false, true}) // one by one, or the whole state
    {
        if (atOnce)
        {
            whole.buttons[South] = true;
            gamepads.SetState(1, whole);
            whole.buttons[South] = false;
            gamepads.SetState(1, whole);
        }
        else
        {
            gamepads.SetButton(1, GamepadButton::South, true);
            gamepads.SetButton(1, GamepadButton::South, false);
        }
        ASSERT_TRUE(gamepads.GetState(0, state));
        EXPECT_TRUE(state.Button(GamepadButton::South));
        gamepads.EndFrame();
        ASSERT_TRUE(gamepads.GetState(0, state));
        EXPECT_FALSE(state.Button(GamepadButton::South));
    }
}

TEST(DeviceGamepadsTest, ThePressAGamepadIsFoundByCountsAsOne)
{
    DeviceGamepads gamepads;
    gamepads.Connect(1, "a");
    gamepads.SetButton(1, GamepadButton::South, true);
    gamepads.SetButton(1, GamepadButton::South, false);
    GamepadState state;
    ASSERT_TRUE(gamepads.GetState(0, state));
    EXPECT_FALSE(state.Button(GamepadButton::South)) << "how it is in its first frame is how it rests";
    gamepads.EndFrame();
    ASSERT_TRUE(gamepads.GetState(0, state));
    EXPECT_TRUE(state.Button(GamepadButton::South));
    gamepads.EndFrame();
    ASSERT_TRUE(gamepads.GetState(0, state));
    EXPECT_FALSE(state.Button(GamepadButton::South));
}

TEST(DeviceGamepadsTest, NoMoreThanTheSlots)
{
    DeviceGamepads gamepads;
    for (int i = 0; i < MaxGamepads; ++i)
    {
        EXPECT_EQ(gamepads.Connect(100 + i, "pad"), i);
    }
    EXPECT_EQ(gamepads.Connect(500, "one too many"), -1);
    gamepads.SetButton(500, GamepadButton::South, true); // nothing to set
    GamepadState state;
    for (const int slot : {-1, MaxGamepads})
    {
        EXPECT_FALSE(gamepads.GetState(slot, state));
        EXPECT_FALSE(gamepads.IsPresent(slot));
        EXPECT_EQ(gamepads.DeviceAt(slot), std::nullopt);
        EXPECT_EQ(gamepads.Name(slot), "");
    }
}

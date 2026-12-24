#ifdef N2ENGINE_SDL_GAMEPADS
#include <gtest/gtest.h>

#include <utility>

#include <SDL3/SDL.h>

#include "engine/input/Gamepads.hpp"
#include "input/SdlGamepads.hpp"

// The desktop's gamepads through SDL (docs/input.html#sdl-gamepads), with SDL's virtual gamepads: nothing real is needed, and a
// real one plugged into the machine doesn't matter (each test finds its own by name)
using namespace N2Engine::Input;

namespace
{
    struct Motors
    {
        Uint16 low = 0;
        Uint16 high = 0;
    };

    bool SDLCALL OnRumble(void *motors, const Uint16 low, const Uint16 high)
    {
        *static_cast<Motors *>(motors) = {low, high};
        return true;
    }

    SDL_JoystickID Attach(const char *name, const Uint16 vendor, const Uint16 product, Motors *motors)
    {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.vendor_id = vendor;
        desc.product_id = product;
        desc.name = name;
        desc.userdata = motors;
        desc.Rumble = OnRumble;
        return SDL_AttachVirtualJoystick(&desc);
    }

    int SlotOf(const SdlGamepads &gamepads, const Uint16 vendor, const Uint16 product)
    {
        for (int id = 0; id < MaxGamepads; ++id)
        {
            const GamepadIdentity identity = gamepads.Identity(id);
            if (identity.vendor == vendor && identity.product == product)
            {
                return id;
            }
        }
        return -1;
    }
}

TEST(SdlGamepadsTest, AVirtualGamepadIsReadAndRumbles)
{
    // Ids no real controller has
    constexpr Uint16 Vendor = 0x6e32;
    constexpr Uint16 Product = 0x0606;
    SdlGamepads gamepads;
    EXPECT_EQ(SdlGamepads::Current(), &gamepads);
    gamepads.Update();
    ASSERT_TRUE(SDL_WasInit(SDL_INIT_GAMEPAD)) << SDL_GetError();
    EXPECT_EQ(SlotOf(gamepads, Vendor, Product), -1);

    Motors motors;
    const SDL_JoystickID joystick = Attach("N2 PS4 test pad", Vendor, Product, &motors);
    ASSERT_NE(joystick, 0u) << SDL_GetError();
    gamepads.Update();
    const int id = SlotOf(gamepads, Vendor, Product);
    ASSERT_GE(id, 0) << "found in the update after it was plugged in";
    EXPECT_TRUE(gamepads.IsPresent(id));
    ASSERT_TRUE(gamepads.IsGamepad(id));
    EXPECT_FALSE(gamepads.Name(id).empty());

    SDL_Joystick *pad = SDL_GetJoystickFromID(joystick);
    ASSERT_NE(pad, nullptr);
    ASSERT_TRUE(SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN));
    ASSERT_TRUE(SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN));
    gamepads.Update();
    GamepadState state;
    ASSERT_TRUE(gamepads.GetState(id, state));
    EXPECT_FALSE(state.Button(GamepadButton::South));
    EXPECT_NEAR(state.Axis(GamepadAxis::LeftX), 0.0f, 0.01f);
    EXPECT_NEAR(state.Axis(GamepadAxis::LeftTrigger), -1.0f, 0.01f) << "released";

    for (const auto &[button, sdlButton] : {std::pair{GamepadButton::South, SDL_GAMEPAD_BUTTON_SOUTH},
                                            std::pair{GamepadButton::North, SDL_GAMEPAD_BUTTON_NORTH},
                                            std::pair{GamepadButton::LeftBumper, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
                                            std::pair{GamepadButton::DpadLeft, SDL_GAMEPAD_BUTTON_DPAD_LEFT}})
    {
        ASSERT_TRUE(SDL_SetJoystickVirtualButton(pad, sdlButton, true));
        gamepads.Update();
        ASSERT_TRUE(gamepads.GetState(id, state));
        for (std::size_t b = 0; b < GamepadButtonCount; ++b)
        {
            EXPECT_EQ(state.buttons[b], b == static_cast<std::size_t>(button)) << b;
        }
        ASSERT_TRUE(SDL_SetJoystickVirtualButton(pad, sdlButton, false));
    }
    ASSERT_TRUE(SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_LEFTY, SDL_JOYSTICK_AXIS_MAX));
    ASSERT_TRUE(SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX, SDL_JOYSTICK_AXIS_MIN));
    ASSERT_TRUE(SDL_SetJoystickVirtualAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX));
    gamepads.Update();
    ASSERT_TRUE(gamepads.GetState(id, state));
    EXPECT_FLOAT_EQ(state.Axis(GamepadAxis::LeftY), 1.0f) << "down, as GLFW has it";
    EXPECT_FLOAT_EQ(state.Axis(GamepadAxis::RightX), -1.0f);
    EXPECT_FLOAT_EQ(state.Axis(GamepadAxis::RightTrigger), 1.0f);

    EXPECT_TRUE(gamepads.Rumble(id, 1.0f, 0.5f));
    EXPECT_EQ(motors.low, 65535);
    EXPECT_NEAR(motors.high, 32768, 1);
    EXPECT_TRUE(gamepads.Rumble(id, 0.0f, 0.0f));
    EXPECT_EQ(motors.low, 0);
    EXPECT_FALSE(gamepads.Rumble(-1, 1.0f, 1.0f));
    EXPECT_FALSE(gamepads.Rumble(MaxGamepads, 1.0f, 1.0f));

    ASSERT_TRUE(SDL_DetachVirtualJoystick(joystick));
    gamepads.Update();
    EXPECT_FALSE(gamepads.IsPresent(id));
    EXPECT_FALSE(gamepads.GetState(id, state));
    EXPECT_FALSE(gamepads.Rumble(id, 1.0f, 1.0f));
}

TEST(SdlGamepadsTest, TypesAndSlotsAreKept)
{
    SdlGamepads gamepads;
    gamepads.Start(); // as asking for the list before the first update does
    ASSERT_TRUE(SDL_WasInit(SDL_INIT_GAMEPAD)) << SDL_GetError();
    Motors motors;
    const SDL_JoystickID first = Attach("N2 first", 0x6e32, 0x0001, &motors);
    const SDL_JoystickID dualSense = Attach("N2 second", 0x054c, 0x0ce6, &motors);
    ASSERT_NE(first, 0u);
    ASSERT_NE(dualSense, 0u);
    gamepads.Update();
    const int firstSlot = SlotOf(gamepads, 0x6e32, 0x0001);
    const int sonySlot = SlotOf(gamepads, 0x054c, 0x0ce6);
    ASSERT_GE(firstSlot, 0);
    ASSERT_GE(sonySlot, 0);
    EXPECT_EQ(GamepadTypeOf(gamepads.Identity(sonySlot), gamepads.Name(sonySlot)), GamepadType::PlayStation);

    ASSERT_TRUE(SDL_DetachVirtualJoystick(first));
    gamepads.Update();
    EXPECT_FALSE(gamepads.IsPresent(firstSlot));
    EXPECT_EQ(SlotOf(gamepads, 0x054c, 0x0ce6), sonySlot) << "the other keeps its slot";
    const SDL_JoystickID third = Attach("N2 third", 0x6e32, 0x0003, &motors);
    gamepads.Update();
    EXPECT_EQ(SlotOf(gamepads, 0x6e32, 0x0003), firstSlot) << "the first free one";
    SDL_DetachVirtualJoystick(third);
    SDL_DetachVirtualJoystick(dualSense);
}
#endif

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "engine/input/GamepadSource.hpp"
#include "engine/input/Gamepads.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/input/InputBindingFactory.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/input/InputValue.hpp"
#include "engine/input/Rumble.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#endif

// Which gamepad is which (docs/input.html#gamepads): its type, the one used last, and the XInput user behind a slot
using namespace N2Engine;
using namespace N2Engine::Input;

namespace
{
    /// Gamepads read from here for one test, with nothing remembered on either side
    struct ScopedPads
    {
        InjectedGamepads pads;
        const GamepadSource *previous;
        ScopedPads() : previous(GamepadSource::Set(&pads)) { Gamepads::Reset(); }
        ~ScopedPads()
        {
            GamepadSource::Set(previous);
            Gamepads::Reset();
        }
    };

    GamepadState Resting()
    {
        GamepadState state;
        state.axes[static_cast<std::size_t>(GamepadAxis::LeftTrigger)] = -1.0f;
        state.axes[static_cast<std::size_t>(GamepadAxis::RightTrigger)] = -1.0f;
        return state;
    }

    GamepadState With(const GamepadButton button)
    {
        GamepadState state = Resting();
        state.buttons[static_cast<std::size_t>(button)] = true;
        return state;
    }

    GamepadState With(const GamepadAxis axis, const float value)
    {
        GamepadState state = Resting();
        state.axes[static_cast<std::size_t>(axis)] = value;
        return state;
    }

    GamepadType TypeOf(const std::string &guid, const std::string &name)
    {
        return GamepadTypeOf(GamepadIdentityFromGuid(guid), name);
    }
}

TEST(GamepadTypeTest, GuidsHoldVendorAndProduct)
{
    const GamepadIdentity pro = GamepadIdentityFromGuid("030000007e0500000920000000000000");
    EXPECT_EQ(pro.vendor, 0x057e);
    EXPECT_EQ(pro.product, 0x2009);
    EXPECT_FALSE(pro.xinput);
    EXPECT_TRUE(GamepadIdentityFromGuid("78696e70757401000000000000000000").xinput);
    // A GUID that holds a name, a short one and one that isn't hex: nothing known
    EXPECT_EQ(GamepadIdentityFromGuid("05000000576972656c65737320436f00"), GamepadIdentity{});
    EXPECT_EQ(GamepadIdentityFromGuid("0300"), GamepadIdentity{});
    EXPECT_EQ(GamepadIdentityFromGuid("03000000zz050000092000000000000"), GamepadIdentity{});
    EXPECT_EQ(GamepadIdentityFromGuid("03000000zz0500000920000000000000"), GamepadIdentity{});
}

TEST(GamepadTypeTest, TheVendorDecidesThenTheName)
{
    EXPECT_EQ(TypeOf("030000007e0500000920000000000000", "Wireless Gamepad"), GamepadType::Switch);
    EXPECT_EQ(TypeOf("030000004c050000e60c000000000000", "Wireless Controller"), GamepadType::PlayStation);
    EXPECT_EQ(TypeOf("030000005e040000130b000000000000", "Controller"), GamepadType::Xbox);
    EXPECT_EQ(TypeOf("78696e70757401000000000000000000", "Whatever"), GamepadType::Xbox);
    // Other makers
    EXPECT_EQ(TypeOf("03000000d620000011a7000000020000", "Nintendo Switch Core (Plus) Wired Controller"),
              GamepadType::Switch);
    EXPECT_EQ(TypeOf("030000000d0f00005e00000000000000", "Hori Fighting Commander 4 (PS4)"), GamepadType::PlayStation);
    EXPECT_EQ(TypeOf("", "Generic X-Box pad"), GamepadType::Xbox);
    EXPECT_EQ(TypeOf("", "Retro Pad"), GamepadType::Unknown);
    EXPECT_EQ(TypeOf("", ""), GamepadType::Unknown);
}

TEST(GamepadTypeTest, BrowsersPutTheIdsInTheName)
{
    const GamepadIdentity chromium =
        GamepadIdentityFromName("Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)");
    EXPECT_EQ(chromium.vendor, 0x054c);
    EXPECT_EQ(chromium.product, 0x0ce6);
    EXPECT_EQ(GamepadIdentityFromName("057e-2009-Pro Controller").vendor, 0x057e);
    EXPECT_EQ(GamepadIdentityFromName("Xbox 360 Controller"), GamepadIdentity{});
    EXPECT_EQ(GamepadIdentityFromName("Vendor: 05 Product: "), GamepadIdentity{});
    EXPECT_EQ(GamepadIdentityFromName("some-thing-else"), GamepadIdentity{});
}

TEST(GamepadsTest, TheListHasTypeAndMapping)
{
    ScopedPads scoped;
    scoped.pads.Connect(0, "057e-2009-Pro Controller", Resting());
    scoped.pads.Connect(2, "Odd Stick", std::nullopt);
    const auto list = InputSystem::GetConnectedGamepads();
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[0].type, GamepadType::Switch);
    EXPECT_TRUE(list[0].mapped);
    EXPECT_EQ(list[1].gamepadId, 2);
    EXPECT_FALSE(list[1].mapped);
    EXPECT_EQ(list[1].deviceName, "Odd Stick");
    EXPECT_EQ(list[1].type, GamepadType::Unknown);
}

TEST(GamepadsTest, AnyReadsTheOneUsedLast)
{
    ScopedPads scoped;
    GamepadButtonBinding south(nullptr, GamepadButton::South, AnyGamepad);
    scoped.pads.Connect(0, "A", Resting());
    scoped.pads.Connect(1, "B", Resting());
    Gamepads::Update(nullptr);
    EXPECT_FALSE(Gamepads::LastUsed().has_value());
    EXPECT_FALSE(south.getValue().asBool());

    scoped.pads.Connect(1, "B", With(GamepadButton::South));
    Gamepads::Update(nullptr);
    EXPECT_EQ(Gamepads::LastUsed(), 1);
    EXPECT_TRUE(south.getValue().asBool()) << "in the frame it is pressed";

    // A stick past half way takes over; a little drift does not
    scoped.pads.Connect(0, "A", With(GamepadAxis::LeftX, 0.3f));
    Gamepads::Update(nullptr);
    EXPECT_EQ(Gamepads::LastUsed(), 1);
    scoped.pads.Connect(0, "A", With(GamepadAxis::LeftX, 0.9f));
    Gamepads::Update(nullptr);
    EXPECT_EQ(Gamepads::LastUsed(), 0);
    EXPECT_FALSE(south.getValue().asBool()) << "South is held on the other one";

    scoped.pads.Disconnect(0);
    Gamepads::Update(nullptr);
    EXPECT_FALSE(Gamepads::LastUsed().has_value()) << "unplugged";
}

TEST(GamepadsTest, WhatIsHeldFromTheStartIsNotUse)
{
    ScopedPads scoped;
    GamepadState stuck;
    stuck.buttons.fill(true);
    stuck.axes.fill(1.0f);
    scoped.pads.Connect(0, "Stuck", stuck);
    scoped.pads.Connect(1, "Pad", Resting());
    Gamepads::Update(nullptr);
    Gamepads::Update(nullptr);
    EXPECT_FALSE(Gamepads::LastUsed().has_value());
    scoped.pads.Connect(1, "Pad", With(GamepadAxis::RightTrigger, 0.2f));
    Gamepads::Update(nullptr);
    EXPECT_EQ(Gamepads::LastUsed(), 1);
}

TEST(GamepadsTest, AnyInAnActionMap)
{
    const auto binding = CreateBindingFromJson(
        nullptr, {{"type", "GamepadButton"}, {"button", "South"}, {"gamepadId", "any"}});
    ASSERT_TRUE(binding.has_value());
    EXPECT_EQ((*binding)->Serialize()["gamepadId"], "any");
    const auto stick = CreateBindingFromJson(
        nullptr, {{"type", "GamepadStick"}, {"xAxis", "LeftX"}, {"yAxis", "LeftY"}, {"gamepadId", "any"}});
    ASSERT_TRUE(stick.has_value());
    EXPECT_EQ((*stick)->Serialize()["gamepadId"], "any");
}

TEST(GamepadsTest, RumbleOnAnyGoesToTheOneUsedLast)
{
    struct Output final : RumbleOutput
    {
        int gamepad = -1;
        int changes = 0;
        bool Set(const int id, float, float) override
        {
            gamepad = id;
            return true;
        }
        void GamepadsChanged() override { ++changes; }
    } output;
    RumbleOutput *previous = Rumble::SetOutput(&output);
    {
        ScopedPads scoped;
        EXPECT_FALSE(Rumble::Start(AnyGamepad, 1.0f, 1.0f, 0.0)) << "none used yet";
        scoped.pads.Connect(5, "Pad", Resting());
        Gamepads::Update(nullptr);
        EXPECT_EQ(output.changes, 1);
        scoped.pads.Connect(5, "Pad", With(GamepadButton::East));
        Gamepads::Update(nullptr);
        EXPECT_EQ(output.changes, 1) << "nothing was plugged in";
        EXPECT_TRUE(Rumble::Start(AnyGamepad, 1.0f, 1.0f, 0.0));
        EXPECT_EQ(output.gamepad, 5);
        Rumble::StopAll();
    }
    Rumble::SetOutput(previous);
}

TEST(XInputSlotsTest, ASlotThatIsNotXInputHasNoUser)
{
    // A Switch Pro at 0, an Xbox pad at 1
    XInputSlots slots;
    std::array<bool, MaxGamepads> xinput{};
    xinput[1] = true;
    slots.Assign(xinput, {true, false, false, false});
    EXPECT_EQ(slots.UserOf(0), -1);
    EXPECT_EQ(slots.UserOf(1), 0);
    EXPECT_EQ(slots.UserOf(-1), -1);
    EXPECT_EQ(slots.UserOf(MaxGamepads), -1);
}

TEST(XInputSlotsTest, SlotsKeepTheirUsers)
{
    XInputSlots slots;
    std::array<bool, MaxGamepads> xinput{};
    xinput[0] = true;
    slots.Assign(xinput, {false, true, false, false});
    EXPECT_EQ(slots.UserOf(0), 1);
    // User 0 is plugged in second: it gets the second slot, though its number is lower
    xinput[1] = true;
    slots.Assign(xinput, {true, true, false, false});
    EXPECT_EQ(slots.UserOf(0), 1);
    EXPECT_EQ(slots.UserOf(1), 0);
    // The first is unplugged
    xinput[0] = false;
    slots.Assign(xinput, {true, false, false, false});
    EXPECT_EQ(slots.UserOf(0), -1);
    EXPECT_EQ(slots.UserOf(1), 0);
}

#ifdef N2ENGINE_SCRIPTING_ENABLED
TEST(GamepadsLuaTest, ListAndLastUsedFromLua)
{
    ScopedPads scoped;
    ASSERT_TRUE(Scripting::LuaRuntime::Instance().Initialize());
    auto &lua = Scripting::LuaRuntime::Instance().GetState();
    scoped.pads.Connect(1, "Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)", Resting());
    Gamepads::Update(nullptr);
    const sol::protected_function_result listed = lua.safe_script(
        "local l = Input.GetConnectedGamepads(); "
        "return #l == 1 and l[1].id == 1 and l[1].mapped and l[1].type == 'playstation' "
        "and Input.GetLastUsedGamepad() == nil",
        sol::script_pass_on_error);
    ASSERT_TRUE(listed.valid());
    EXPECT_TRUE(listed.get<bool>());

    scoped.pads.Connect(1, "Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)",
                        With(GamepadButton::South));
    Gamepads::Update(nullptr);
    const sol::protected_function_result used =
        lua.safe_script("return Input.GetLastUsedGamepad()", sol::script_pass_on_error);
    ASSERT_TRUE(used.valid());
    EXPECT_EQ(used.get<int>(), 1);

    const sol::protected_function_result wrong =
        lua.safe_script("Input.SetGamepadRumble(1, 1, 0, 'first')", sol::script_pass_on_error);
    EXPECT_FALSE(wrong.valid());
}
#endif

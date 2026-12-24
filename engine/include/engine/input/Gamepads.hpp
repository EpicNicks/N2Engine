#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "engine/input/InputDevice.hpp"

namespace N2Engine::Input
{
    /// Whose button labels a gamepad wears: A B X Y, cross circle square triangle, or B A Y X
    enum class GamepadType
    {
        Unknown,
        Xbox,
        PlayStation,
        Switch
    };

    /// "xbox", "playstation", "switch" or "unknown" (the names Lua sees)
    [[nodiscard]] std::string_view GamepadTypeName(GamepadType type);

    /// Reads a joystick GUID as GLFW and SDL write it (32 hex digits): the USB vendor and product, or that it is an
    /// XInput controller (Windows). All zero when the GUID holds neither.
    [[nodiscard]] GamepadIdentity GamepadIdentityFromGuid(std::string_view guid);
    /// Reads the vendor and product a browser puts in a gamepad's id: "... Vendor: 054c Product: 0ce6)" (Chromium,
    /// Safari) or "054c-0ce6-..." (Firefox). All zero when the name holds neither.
    [[nodiscard]] GamepadIdentity GamepadIdentityFromName(std::string_view name);
    /// The type by the vendor where it is known, else by what the name says
    [[nodiscard]] GamepadType GamepadTypeOf(const GamepadIdentity &identity, std::string_view name);

    /**
     * Follows the gamepads from frame to frame: which one was used last, which is what AnyGamepad ("any" in an action map)
     * reads, and when one is plugged in or out. InputSystem::Update calls Update before it reads the action maps, so a
     * press is seen in the frame it happens.
     *
     * A gamepad is used when one of its buttons goes down, or a stick or trigger moves more than half its way from where it
     * was when the gamepad appeared. What was held already when it appeared doesn't count, so a device that reports every
     * button as held never takes over from the player's gamepad.
     *
     * Main thread only.
     */
    class Gamepads
    {
    public:
        static void Update(const InputDevice *device);
        /// The slot of the gamepad used last, or nullopt when none has been used since it was connected
        [[nodiscard]] static std::optional<int> LastUsed();
        /// Forgets everything (tests; the input system when it shuts down)
        static void Reset();

        static constexpr float UsedAt = 0.5f;

    private:
        struct Slot
        {
            bool present = false;
            bool mapped = false;
            GamepadIdentity identity;
            std::array<bool, GamepadButtonCount> held{};
            std::array<float, GamepadAxisCount> rest{};
            std::array<bool, GamepadAxisCount> moved{};
        };
        static std::array<Slot, MaxGamepads> &Slots();
        static std::optional<int> &Last();
    };

    /**
     * Which XInput user (0 to 3) is behind each joystick slot. XInput numbers its controllers itself, and GLFW doesn't say
     * which user a slot stands for, so it is worked out whenever a gamepad comes or goes: a slot keeps its user as long as
     * both are there, and new slots take the free users in order, which is how GLFW hands them out.
     */
    class XInputSlots
    {
    public:
        static constexpr int Users = 4;
        void Assign(const std::array<bool, MaxGamepads> &isXInput, const std::array<bool, Users> &connected);
        /// The slot's user, or -1 when it isn't an XInput controller
        [[nodiscard]] int UserOf(int slot) const;

    private:
        std::array<int, MaxGamepads> _users = Unassigned();
        static constexpr std::array<int, MaxGamepads> Unassigned()
        {
            std::array<int, MaxGamepads> users{};
            users.fill(-1);
            return users;
        }
    };
}

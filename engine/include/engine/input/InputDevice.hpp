#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <math/Vector2.hpp>

#include "engine/input/InputTypes.hpp"

namespace N2Engine::Input
{
    /// How many of each the engine knows (InputTypes.hpp)
    inline constexpr std::size_t GamepadButtonCount = static_cast<std::size_t>(GamepadButton::DpadLeft) + 1;
    inline constexpr std::size_t GamepadAxisCount = static_cast<std::size_t>(GamepadAxis::RightTrigger) + 1;
    /// The most gamepads a device reports (GLFW's joystick slots)
    inline constexpr int MaxGamepads = 16;

    /// A gamepad as it is now, in engine codes: buttons by GamepadButton, axes by GamepadAxis. Sticks are -1..1 (y down is
    /// +1, as GLFW reports it); triggers rest at -1 and are +1 fully pressed (InputBinding maps them to 0..1).
    struct GamepadState
    {
        std::array<bool, GamepadButtonCount> buttons{};
        std::array<float, GamepadAxisCount> axes{};

        [[nodiscard]] bool Button(GamepadButton button) const { return buttons[static_cast<std::size_t>(button)]; }
        [[nodiscard]] float Axis(GamepadAxis axis) const { return axes[static_cast<std::size_t>(axis)]; }
    };

    /// In place of a slot: the gamepad used last (Gamepads.hpp). "any" in an action map's JSON.
    inline constexpr int AnyGamepad = -1;

    /// Whose button labels a gamepad wears: A B X Y, cross circle square triangle, or B A Y X
    enum class GamepadType
    {
        Unknown,
        Xbox,
        PlayStation,
        Switch
    };

    /// What a gamepad says it is: its USB vendor and product (0 when it doesn't tell), or that it is one of Windows' XInput
    /// controllers, which hide theirs
    struct GamepadIdentity
    {
        std::uint16_t vendor = 0;
        std::uint16_t product = 0;
        bool xinput = false;
        /// Where the device knows it for sure (SDL); otherwise GamepadTypeOf goes by the rest
        GamepadType type = GamepadType::Unknown;

        bool operator==(const GamepadIdentity &) const = default;
    };

    /// A cursor position in double precision (InputDevice::PreciseCursorPosition)
    struct CursorPoint
    {
        double x = 0.0;
        double y = 0.0;
    };

    /**
     * Where the input system reads the devices from (build targets stage 5; docs/input.html#devices): keys, mouse buttons,
     * the cursor, scroll, typed text and gamepads, all in engine codes. The desktop's is GLFW's (GlfwInputDevice, the only
     * code that knows GLFW's key, button and axis numbers); later platforms bring their own through the platform layer.
     * Without a window there is no device: nothing is pressed, and hosts inject input instead (KeySource, Mouse's
     * InjectPointer, Touchscreen).
     */
    class InputDevice
    {
    public:
        virtual ~InputDevice() = default;

        /// Whether the key is held. Key::Unknown never is.
        [[nodiscard]] virtual bool IsKeyDown(Key key) const = 0;
        [[nodiscard]] virtual bool IsMouseButtonDown(MouseButton button) const = 0;
        /// The cursor in window coordinates (top-left origin, y down), or nullopt when the device can't tell
        [[nodiscard]] virtual std::optional<Math::Vector2> CursorPosition() const = 0;

        /// Reads the gamepads anew, for a device that has to be told when (once a frame, before the action maps)
        virtual void UpdateGamepads() {}
        /// Whether a gamepad is connected at slot id, and if so its state
        [[nodiscard]] virtual bool GetGamepadState(int id, GamepadState &state) const = 0;
        /// A joystick at slot id (a gamepad or not), and whether it has a gamepad mapping
        [[nodiscard]] virtual bool IsJoystickPresent(int id) const = 0;
        [[nodiscard]] virtual bool IsGamepad(int id) const = 0;
        /// The device's name for a joystick or gamepad slot ("" when there is none)
        [[nodiscard]] virtual std::string GamepadName(int id) const = 0;

        /// What the device at a slot says it is; all zero when it doesn't tell (GamepadIdentityAt then tries the name)
        [[nodiscard]] virtual GamepadIdentity GetGamepadIdentity(const int id) const { (void)id; return {}; }

        /// Sets the two motors of the gamepad at a slot, 0..1 each, until the next call (0, 0 stops); false when it can't.
        /// Used where the platform has no rumble output of its own (Rumble.hpp: Android and iOS). Only the gamepad ever
        /// shakes, not the phone.
        virtual bool SetGamepadRumble(const int id, const float lowFrequency, const float highFrequency)
        {
            (void)id, (void)lowFrequency, (void)highFrequency;
            return false;
        }

        /// Sticky keys and mouse buttons: a press shorter than a frame is still seen once (GLFW's sticky input modes)
        virtual void SetStickyInput(bool sticky) = 0;
        /// Called with each scroll (x, y), as it arrives; an empty function stops it
        virtual void SetScrollHandler(std::function<void(Math::Vector2)> handler) = 0;
        /// Called with each typed Unicode code point, as it arrives; an empty function stops it
        virtual void SetTextHandler(std::function<void(unsigned int)> handler) = 0;

        // The cursor's mode (issue #556; docs/input.html#cursor-modes). Mouse decides what is asked for (the game's mode,
        // released while the window is not focused); a device only applies it. The defaults are a device without a
        // cursor to change: only Normal applies.

        /// Applies the mode to the system cursor; false when the device cannot (nothing changed then)
        virtual bool ApplyCursorMode(const CursorMode mode) { return mode == CursorMode::Normal; }
        /// The cursor with full precision, in window coordinates. While Locked it is a virtual position that keeps
        /// growing with movement and can be far outside the window, so Mouse takes differences of it before
        /// converting to float.
        [[nodiscard]] virtual std::optional<CursorPoint> PreciseCursorPosition() const
        {
            const auto position = CursorPosition();
            if (!position)
            {
                return std::nullopt;
            }
            return CursorPoint{position->x, position->y};
        }
        /// The window's size in the cursor's coordinates (not the framebuffer's pixels), or nullopt when unknown
        [[nodiscard]] virtual std::optional<Math::Vector2> CursorAreaSize() const { return std::nullopt; }
        /// Whether the window has the keyboard focus (true for a device that cannot tell)
        [[nodiscard]] virtual bool IsFocused() const { return true; }
        /// Unscaled, unaccelerated motion while Locked, where the system has it; returns whether it is now on
        virtual bool SetRawMotion(const bool on) { (void)on; return false; }
    };
}

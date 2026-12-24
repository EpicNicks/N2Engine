#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "engine/input/InputDevice.hpp"

struct SDL_Gamepad;

namespace N2Engine::Input
{
    /**
     * The desktop's gamepads, read and rumbled through SDL (issue #606; docs/input.html#sdl-gamepads). GLFW reads a
     * controller as Windows describes it, which is wrong for some (a Switch Pro Controller on USB reads as buttons pressed at
     * random), and has no rumble. SDL speaks to PlayStation, Switch and Xbox controllers in their own protocols.
     *
     * Private to the engine: GlfwInputDevice owns the one instance and answers the gamepad half of InputDevice from it. SDL is
     * started for its gamepads alone (no window, no signal handlers) at the first Update or question, so a program that never polls input
     * never touches a controller. Slots are kept as GLFW keeps them: a gamepad has the first free one until it is unplugged.
     *
     * Main thread only.
     */
    class SdlGamepads
    {
    public:
        SdlGamepads();
        ~SdlGamepads();
        SdlGamepads(const SdlGamepads &) = delete;
        SdlGamepads &operator=(const SdlGamepads &) = delete;

        /// The instance the window's device has, or nullptr (rumble goes through it)
        [[nodiscard]] static SdlGamepads *Current();

        /// Starts SDL and finds the gamepads there are, the first time; nothing after that. For whoever asks before the first Update
        void Start();
        /// Reads every gamepad, and finds those plugged in or out
        void Update();

        [[nodiscard]] bool GetState(int id, GamepadState &state) const;
        [[nodiscard]] bool IsPresent(int id) const;
        [[nodiscard]] bool IsGamepad(int id) const;
        [[nodiscard]] std::string Name(int id) const;
        [[nodiscard]] GamepadIdentity Identity(int id) const;
        /// Both motors, 0..1, until the next call; false when there is no gamepad there or it can't rumble
        bool Rumble(int id, float low, float high) const;

    private:
        struct Slot
        {
            std::uint32_t joystick = 0; // SDL_JoystickID; 0: empty
            SDL_Gamepad *gamepad = nullptr; // nullptr: a joystick with no gamepad mapping, or one that would not open
        };
        [[nodiscard]] const Slot *Find(int id) const;
        void FindDevices();

        std::array<Slot, MaxGamepads> _slots{};
        bool _tried = false;
        bool _started = false;
    };
}

#pragma once

#include <engine/input/DeviceGamepads.hpp>

namespace N2Engine::Ios
{
    /**
     * The game controllers (issue #606; docs/apple.html#ios-gamepads): GameController's, which must have the extended gamepad's
     * buttons and sticks (a Siri Remote has not), and Core Haptics for their motors. Main thread only.
     */
    class IosGamepads
    {
    public:
        IosGamepads();
        ~IosGamepads();
        IosGamepads(const IosGamepads &) = delete;
        IosGamepads &operator=(const IosGamepads &) = delete;

        /// Takes in and lets go what came and went, and reads the state of each. Once a frame, before the engine's
        void Update();
        /// A frame has read them
        void EndFrame() { _gamepads.EndFrame(); }
        /// Sets the motors of the gamepad at a slot; false when it has none
        bool Rumble(int slot, float lowFrequency, float highFrequency);

        [[nodiscard]] const Input::DeviceGamepads &Slots() const { return _gamepads; }

    private:
        Input::DeviceGamepads _gamepads;
        void *_controllers; // an NSMutableDictionary of the controllers by their number, for the Objective-C++ side
        Input::DeviceGamepads::Device _nextNumber = 1;
    };
}

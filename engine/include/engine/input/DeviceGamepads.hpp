#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "engine/input/InputDevice.hpp"

namespace N2Engine::Input
{
    /**
     * Which of the system's gamepads holds which slot, for a platform that tells of them one by one (Android and iOS;
     * issue #606): each with its state, its name and what it says it is. A gamepad takes the lowest free slot and keeps it
     * until it goes, so the others' slots don't move; what it held is let go with it. A button pressed and released between
     * two frames reads as held for one, like the keys. One that was pressed as the gamepad appeared reads as pressed in the
     * frame after, so that it counts as a press. Main thread only.
     */
    class DeviceGamepads
    {
    public:
        /// The system's own number for a gamepad
        using Device = std::int64_t;

        /// The gamepad is there: its slot, the one it had if it was there already (name and identity are taken anew), or -1
        /// when every slot is taken, or one has gone since the last EndFrame: a frame sees the slot empty before another
        /// gamepad has it (ask again after the frame)
        int Connect(Device device, std::string name, const GamepadIdentity &identity = {});
        void Disconnect(Device device);

        [[nodiscard]] int SlotOf(Device device) const;
        [[nodiscard]] std::optional<Device> DeviceAt(int slot) const;

        // What the gamepad reads; nothing for one that has no slot
        void SetButton(Device device, GamepadButton button, bool down);
        void SetAxis(Device device, GamepadAxis axis, float value);
        void SetState(Device device, const GamepadState &state);
        /// Every button up, every stick centred and every trigger at rest
        void ReleaseAll();
        /// A frame has read the gamepads
        void EndFrame();

        [[nodiscard]] bool GetState(int slot, GamepadState &state) const;
        [[nodiscard]] bool IsPresent(const int slot) const { return DeviceAt(slot).has_value(); }
        [[nodiscard]] std::string Name(int slot) const;
        [[nodiscard]] GamepadIdentity Identity(int slot) const;

        /// Nothing pressed: triggers rest at -1
        [[nodiscard]] static GamepadState AtRest();

    private:
        struct Slot
        {
            Device device = 0;
            std::string name;
            GamepadIdentity identity;
            GamepadState state;
            std::array<bool, GamepadButtonCount> pressed{}; // gone down since the last EndFrame
            bool isNew = true; // no frame has seen it yet: it reads as at rest
        };
        [[nodiscard]] Slot *Find(Device device);
        std::array<std::optional<Slot>, MaxGamepads> _slots;
        bool _oneWent = false; // since the last EndFrame
    };
}

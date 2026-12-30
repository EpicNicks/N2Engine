#include "engine/input/DeviceGamepads.hpp"

#include <algorithm>
#include <functional>
#include <utility>

namespace N2Engine::Input
{
    GamepadState DeviceGamepads::AtRest()
    {
        GamepadState state;
        state.axes[static_cast<std::size_t>(GamepadAxis::LeftTrigger)] = -1.0f;
        state.axes[static_cast<std::size_t>(GamepadAxis::RightTrigger)] = -1.0f;
        return state;
    }

    int DeviceGamepads::Connect(const Device device, std::string name, const GamepadIdentity &identity)
    {
        int slot = SlotOf(device);
        if (slot < 0)
        {
            const auto free = std::ranges::find_if(_slots, [](const auto &taken) { return !taken.has_value(); });
            if (free == _slots.end() || _oneWent)
            {
                return -1;
            }
            *free = Slot{.device = device, .name = {}, .identity = {}, .state = AtRest(), .pressed = {}, .isNew = true};
            slot = static_cast<int>(free - _slots.begin());
        }
        Slot &held = *_slots[static_cast<std::size_t>(slot)];
        held.name = std::move(name);
        held.identity = identity;
        return slot;
    }

    void DeviceGamepads::Disconnect(const Device device)
    {
        if (const int slot = SlotOf(device); slot >= 0)
        {
            _slots[static_cast<std::size_t>(slot)].reset();
            _oneWent = true;
        }
    }

    int DeviceGamepads::SlotOf(const Device device) const
    {
        for (std::size_t slot = 0; slot < _slots.size(); ++slot)
        {
            if (_slots[slot] && _slots[slot]->device == device)
            {
                return static_cast<int>(slot);
            }
        }
        return -1;
    }

    std::optional<DeviceGamepads::Device> DeviceGamepads::DeviceAt(const int slot) const
    {
        if (slot < 0 || slot >= MaxGamepads || !_slots[static_cast<std::size_t>(slot)])
        {
            return std::nullopt;
        }
        return _slots[static_cast<std::size_t>(slot)]->device;
    }

    DeviceGamepads::Slot *DeviceGamepads::Find(const Device device)
    {
        const int slot = SlotOf(device);
        return slot < 0 ? nullptr : &*_slots[static_cast<std::size_t>(slot)];
    }

    void DeviceGamepads::SetButton(const Device device, const GamepadButton button, const bool down)
    {
        if (Slot *slot = Find(device))
        {
            slot->state.buttons[static_cast<std::size_t>(button)] = down;
            slot->pressed[static_cast<std::size_t>(button)] |= down;
        }
    }

    void DeviceGamepads::SetAxis(const Device device, const GamepadAxis axis, const float value)
    {
        if (Slot *slot = Find(device))
        {
            slot->state.axes[static_cast<std::size_t>(axis)] = value;
        }
    }

    void DeviceGamepads::SetState(const Device device, const GamepadState &state)
    {
        if (Slot *slot = Find(device))
        {
            slot->state = state;
            std::ranges::transform(slot->pressed, state.buttons, slot->pressed.begin(), std::logical_or{});
        }
    }

    void DeviceGamepads::ReleaseAll()
    {
        for (auto &slot : _slots)
        {
            if (slot)
            {
                slot->state = AtRest();
                slot->pressed = {};
            }
        }
    }

    void DeviceGamepads::EndFrame()
    {
        _oneWent = false;
        for (auto &slot : _slots)
        {
            if (!slot)
            {
                continue;
            }
            if (!slot->isNew)
            {
                slot->pressed = {}; // what a new one pressed is for the next frame
            }
            slot->isNew = false;
        }
    }

    bool DeviceGamepads::GetState(const int slot, GamepadState &state) const
    {
        if (!IsPresent(slot))
        {
            return false;
        }
        const Slot &held = *_slots[static_cast<std::size_t>(slot)];
        state = AtRest();
        if (!held.isNew)
        {
            state.axes = held.state.axes;
            std::ranges::transform(held.state.buttons, held.pressed, state.buttons.begin(), std::logical_or{});
        }
        return true;
    }

    std::string DeviceGamepads::Name(const int slot) const
    {
        return IsPresent(slot) ? _slots[static_cast<std::size_t>(slot)]->name : std::string();
    }

    GamepadIdentity DeviceGamepads::Identity(const int slot) const
    {
        return IsPresent(slot) ? _slots[static_cast<std::size_t>(slot)]->identity : GamepadIdentity{};
    }
}

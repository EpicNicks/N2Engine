#include "SdlGamepads.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include <SDL3/SDL.h>

#include "engine/Logger.hpp"

namespace N2Engine::Input
{
    namespace
    {
        SdlGamepads *g_current = nullptr;

        constexpr std::array<std::pair<GamepadButton, SDL_GamepadButton>, GamepadButtonCount> Buttons{{
            {GamepadButton::South, SDL_GAMEPAD_BUTTON_SOUTH},
            {GamepadButton::East, SDL_GAMEPAD_BUTTON_EAST},
            {GamepadButton::West, SDL_GAMEPAD_BUTTON_WEST},
            {GamepadButton::North, SDL_GAMEPAD_BUTTON_NORTH},
            {GamepadButton::LeftBumper, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
            {GamepadButton::RightBumper, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
            {GamepadButton::Back, SDL_GAMEPAD_BUTTON_BACK},
            {GamepadButton::Start, SDL_GAMEPAD_BUTTON_START},
            {GamepadButton::Guide, SDL_GAMEPAD_BUTTON_GUIDE},
            {GamepadButton::LeftThumb, SDL_GAMEPAD_BUTTON_LEFT_STICK},
            {GamepadButton::RightThumb, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
            {GamepadButton::DpadUp, SDL_GAMEPAD_BUTTON_DPAD_UP},
            {GamepadButton::DpadRight, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
            {GamepadButton::DpadDown, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
            {GamepadButton::DpadLeft, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
        }};

        float Stick(SDL_Gamepad *gamepad, const SDL_GamepadAxis axis)
        {
            // -32768..32767
            return std::max(-1.0f, static_cast<float>(SDL_GetGamepadAxis(gamepad, axis)) / 32767.0f);
        }

        /// SDL's triggers go from 0 to 32767; the engine's from -1 to 1, as GLFW's
        float Trigger(SDL_Gamepad *gamepad, const SDL_GamepadAxis axis)
        {
            return static_cast<float>(SDL_GetGamepadAxis(gamepad, axis)) / 32767.0f * 2.0f - 1.0f;
        }

        GamepadType TypeOf(const SDL_JoystickID joystick)
        {
            switch (SDL_GetGamepadTypeForID(joystick))
            {
            case SDL_GAMEPAD_TYPE_XBOX360:
            case SDL_GAMEPAD_TYPE_XBOXONE:
                return GamepadType::Xbox;
            case SDL_GAMEPAD_TYPE_PS3:
            case SDL_GAMEPAD_TYPE_PS4:
            case SDL_GAMEPAD_TYPE_PS5:
                return GamepadType::PlayStation;
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
                return GamepadType::Switch;
            default:
                return GamepadType::Unknown; // the vendor or the name may still tell (GamepadTypeOf)
            }
        }
    }

    SdlGamepads::SdlGamepads()
    {
        g_current = this;
    }

    SdlGamepads::~SdlGamepads()
    {
        if (g_current == this)
        {
            g_current = nullptr;
        }
        for (const Slot &slot : _slots)
        {
            if (slot.gamepad != nullptr)
            {
                SDL_CloseGamepad(slot.gamepad);
            }
        }
        if (_started)
        {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        }
    }

    SdlGamepads *SdlGamepads::Current()
    {
        return g_current;
    }

    void SdlGamepads::Start()
    {
        if (_tried)
        {
            return;
        }
        _tried = true;
        // SDL has no window here, so to it the program is always in the background
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        // Windows: devices coming and going are noticed on a thread of SDL's, not through a window it doesn't have
        SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
        // Ctrl+C stays the program's own
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        _started = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!_started)
        {
            Logger::Warn(std::format("No gamepads: SDL did not start ({})", SDL_GetError()));
            return;
        }
        // Read by state, not by event: nobody takes button and axis events from the queue
        SDL_SetJoystickEventsEnabled(false);
        SDL_SetGamepadEventsEnabled(false);
        // (those two calls also silence the coming and going of devices, which Update looks for)
        SDL_SetEventEnabled(SDL_EVENT_JOYSTICK_ADDED, true);
        SDL_SetEventEnabled(SDL_EVENT_JOYSTICK_REMOVED, true);
        SDL_UpdateGamepads();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        FindDevices();
    }

    void SdlGamepads::Update()
    {
        if (!_tried)
        {
            Start();
            return;
        }
        if (!_started)
        {
            return;
        }
        SDL_UpdateGamepads();
        const bool changed = SDL_HasEvent(SDL_EVENT_JOYSTICK_ADDED) || SDL_HasEvent(SDL_EVENT_JOYSTICK_REMOVED);
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        if (changed)
        {
            FindDevices();
        }
    }

    void SdlGamepads::FindDevices()
    {
        int count = 0;
        SDL_JoystickID *joysticks = SDL_GetJoysticks(&count);
        if (joysticks == nullptr)
        {
            return;
        }
        const auto end = joysticks + count;
        for (Slot &slot : _slots)
        {
            if (slot.joystick != 0 && std::find(joysticks, end, slot.joystick) == end)
            {
                if (slot.gamepad != nullptr)
                {
                    SDL_CloseGamepad(slot.gamepad);
                }
                slot = {};
            }
        }
        for (const SDL_JoystickID *joystick = joysticks; joystick != end; ++joystick)
        {
            if (std::ranges::any_of(_slots, [joystick](const Slot &slot) { return slot.joystick == *joystick; }))
            {
                continue;
            }
            const auto free = std::ranges::find_if(_slots, [](const Slot &slot) { return slot.joystick == 0; });
            if (free == _slots.end())
            {
                break;
            }
            free->joystick = *joystick;
            free->gamepad = SDL_IsGamepad(*joystick) ? SDL_OpenGamepad(*joystick) : nullptr;
        }
        SDL_free(joysticks);
    }

    const SdlGamepads::Slot *SdlGamepads::Find(const int id) const
    {
        if (id < 0 || id >= MaxGamepads || _slots[static_cast<std::size_t>(id)].joystick == 0)
        {
            return nullptr;
        }
        return &_slots[static_cast<std::size_t>(id)];
    }

    bool SdlGamepads::GetState(const int id, GamepadState &state) const
    {
        const Slot *slot = Find(id);
        if (slot == nullptr || slot->gamepad == nullptr || !SDL_GamepadConnected(slot->gamepad))
        {
            return false;
        }
        for (const auto &[button, sdlButton] : Buttons)
        {
            state.buttons[static_cast<std::size_t>(button)] = SDL_GetGamepadButton(slot->gamepad, sdlButton);
        }
        const auto axis = [&state](const GamepadAxis a) -> float & { return state.axes[static_cast<std::size_t>(a)]; };
        axis(GamepadAxis::LeftX) = Stick(slot->gamepad, SDL_GAMEPAD_AXIS_LEFTX);
        axis(GamepadAxis::LeftY) = Stick(slot->gamepad, SDL_GAMEPAD_AXIS_LEFTY);
        axis(GamepadAxis::RightX) = Stick(slot->gamepad, SDL_GAMEPAD_AXIS_RIGHTX);
        axis(GamepadAxis::RightY) = Stick(slot->gamepad, SDL_GAMEPAD_AXIS_RIGHTY);
        axis(GamepadAxis::LeftTrigger) = Trigger(slot->gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        axis(GamepadAxis::RightTrigger) = Trigger(slot->gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        return true;
    }

    bool SdlGamepads::IsPresent(const int id) const
    {
        return Find(id) != nullptr;
    }

    bool SdlGamepads::IsGamepad(const int id) const
    {
        const Slot *slot = Find(id);
        return slot != nullptr && slot->gamepad != nullptr;
    }

    std::string SdlGamepads::Name(const int id) const
    {
        const Slot *slot = Find(id);
        if (slot == nullptr)
        {
            return {};
        }
        const char *name = slot->gamepad != nullptr ? SDL_GetGamepadName(slot->gamepad)
                                                    : SDL_GetJoystickNameForID(slot->joystick);
        return name != nullptr ? std::string(name) : std::string();
    }

    GamepadIdentity SdlGamepads::Identity(const int id) const
    {
        GamepadIdentity identity;
        if (const Slot *slot = Find(id))
        {
            identity.vendor = SDL_GetJoystickVendorForID(slot->joystick);
            identity.product = SDL_GetJoystickProductForID(slot->joystick);
            identity.type = TypeOf(slot->joystick);
        }
        return identity;
    }

    bool SdlGamepads::Rumble(const int id, const float low, const float high) const
    {
        const Slot *slot = Find(id);
        if (slot == nullptr || slot->gamepad == nullptr)
        {
            return false;
        }
        const auto speed = [](const float value)
        {
            return static_cast<Uint16>(std::clamp(value, 0.0f, 1.0f) * 65535.0f + 0.5f);
        };
        // 0 ms: until the next call. Input::Rumble keeps the time
        return SDL_RumbleGamepad(slot->gamepad, speed(low), speed(high), 0);
    }
}

#include "engine/input/Rumble.hpp"

#include <algorithm>
#include <cstdint>

#include "engine/Application.hpp"
#include "engine/Window.hpp"
#include "engine/input/GamepadSource.hpp"
#include "engine/input/Gamepads.hpp"

#if defined(N2ENGINE_SDL_GAMEPADS)
#include "SdlGamepads.hpp"
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(N2ENGINE_PLATFORM_WEB)
#include <emscripten/emscripten.h>
#endif

namespace N2Engine::Input
{
    namespace
    {
#if defined(N2ENGINE_SDL_GAMEPADS)
        /// The desktop with SDL: the same gamepads the input device reads, by the same slots
        class SdlOutput final : public RumbleOutput
        {
        public:
            bool Set(const int gamepad, const float low, const float high) override
            {
                const SdlGamepads *gamepads = SdlGamepads::Current();
                return gamepads != nullptr && gamepads->Rumble(gamepad, low, high);
            }
        };
        using PlatformOutput = SdlOutput;
#elif defined(_WIN32)
        // XInput's types, declared here so no XInput header or library is needed at build time
        struct XInputVibration
        {
            std::uint16_t leftMotorSpeed;
            std::uint16_t rightMotorSpeed;
        };
        struct XInputGamepad
        {
            std::uint16_t buttons;
            std::uint8_t leftTrigger, rightTrigger;
            std::int16_t thumbLX, thumbLY, thumbRX, thumbRY;
        };
        struct XInputStateData
        {
            std::uint32_t packetNumber;
            XInputGamepad gamepad;
        };
        using SetStateFn = DWORD(WINAPI *)(DWORD, XInputVibration *);
        using GetStateFn = DWORD(WINAPI *)(DWORD, XInputStateData *);

        class XInputOutput final : public RumbleOutput
        {
        public:
            bool Set(const int gamepad, const float low, const float high) override
            {
                if (!Load())
                {
                    return false;
                }
                if (!_assigned)
                {
                    Assign();
                }
                const int user = _slots.UserOf(gamepad);
                if (user < 0)
                {
                    return false; // not an XInput controller: no other one shakes instead
                }
                XInputVibration v{Speed(low), Speed(high)}; // left motor: low frequency
                return _setState(static_cast<DWORD>(user), &v) == ERROR_SUCCESS;
            }

            void GamepadsChanged() override
            {
                // Only once something has rumbled: a game without rumble never loads XInput. But from then on in step with
                // every change, as the order they come in tells which is which
                if (_assigned)
                {
                    Assign();
                }
            }

        private:
            HMODULE _module = nullptr;
            SetStateFn _setState = nullptr;
            GetStateFn _getState = nullptr;
            bool _tried = false;
            XInputSlots _slots;
            bool _assigned = false;

            void Assign()
            {
                _assigned = true;
                const InputDevice *device = Application::GetInstance().GetWindow().GetInputDevice();
                std::array<bool, Input::MaxGamepads> isXInput{};
                for (int id = 0; id < Input::MaxGamepads; ++id)
                {
                    isXInput[static_cast<std::size_t>(id)] =
                        IsJoystickPresent(device, id) && GamepadIdentityAt(device, id).xinput;
                }
                std::array<bool, XInputSlots::Users> connected{};
                for (DWORD user = 0; user < XInputSlots::Users; ++user)
                {
                    XInputStateData state{};
                    connected[user] = _getState(user, &state) == ERROR_SUCCESS;
                }
                _slots.Assign(isXInput, connected);
            }

            static std::uint16_t Speed(const float value)
            {
                return static_cast<std::uint16_t>(std::clamp(value, 0.0f, 1.0f) * 65535.0f + 0.5f);
            }

            bool Load()
            {
                if (!_tried)
                {
                    _tried = true;
                    for (const char *name : {"xinput1_4.dll", "xinput9_1_0.dll"})
                    {
                        if ((_module = LoadLibraryA(name)) != nullptr)
                        {
                            break;
                        }
                    }
                    if (_module != nullptr)
                    {
                        _setState = reinterpret_cast<SetStateFn>(GetProcAddress(_module, "XInputSetState"));
                        _getState = reinterpret_cast<GetStateFn>(GetProcAddress(_module, "XInputGetState"));
                    }
                }
                return _setState != nullptr && _getState != nullptr;
            }
        };
        using PlatformOutput = XInputOutput;
#elif defined(N2ENGINE_PLATFORM_WEB)
        // The rumble is replayed for its whole length by the module (it stops it with 0, 0), so the browser is asked
        // for a long effect and reset when stopped
        EM_JS(int, n2_web_rumble, (int gamepad, double low, double high), {
            const pads = (typeof navigator !== 'undefined' && navigator.getGamepads) ? navigator.getGamepads() : [];
            const pad = pads ? pads[gamepad] : null;
            const actuator = pad ? pad.vibrationActuator : null;
            if (!actuator) return 0;
            if (low <= 0 && high <= 0) {
                if (actuator.reset) actuator.reset();
                return 1;
            }
            actuator.playEffect('dual-rumble', {duration: 5000, strongMagnitude: low, weakMagnitude: high});
            return 1;
        });

        class WebOutput final : public RumbleOutput
        {
        public:
            bool Set(const int gamepad, const float low, const float high) override
            {
                return n2_web_rumble(gamepad, std::clamp(low, 0.0f, 1.0f), std::clamp(high, 0.0f, 1.0f)) != 0;
            }
        };
        using PlatformOutput = WebOutput;
#else
        /// Android and iOS: the window's device, which reads the same gamepad at that slot. It has none on a desktop without SDL
        class DeviceOutput final : public RumbleOutput
        {
        public:
            bool Set(const int gamepad, const float low, const float high) override
            {
                InputDevice *device = GamepadSource::Get() == nullptr ? Application::GetInstance().GetWindow().GetInputDevice() : nullptr;
                return device != nullptr && device->SetGamepadRumble(gamepad, std::clamp(low, 0.0f, 1.0f), std::clamp(high, 0.0f, 1.0f));
            }
        };
        using PlatformOutput = DeviceOutput;
#endif

        RumbleOutput *installed = nullptr;
    }

    std::array<Rumble::State, Rumble::MaxGamepads> &Rumble::States()
    {
        static std::array<State, MaxGamepads> states{};
        return states;
    }

    RumbleOutput &Rumble::Output()
    {
        static PlatformOutput platform;
        return installed != nullptr ? *installed : platform;
    }

    RumbleOutput *Rumble::SetOutput(RumbleOutput *output)
    {
        RumbleOutput *previous = installed;
        installed = output;
        return previous;
    }

    bool Rumble::Start(int gamepad, const float lowFrequency, const float highFrequency, const double seconds,
                       const Clock::time_point now)
    {
        if (gamepad == AnyGamepad)
        {
            gamepad = Gamepads::LastUsed().value_or(AnyGamepad); // none used yet: out of range, below
        }
        if (gamepad < 0 || gamepad >= MaxGamepads)
        {
            return false;
        }
        State &state = States()[gamepad];
        if (!Output().Set(gamepad, lowFrequency, highFrequency))
        {
            state = {};
            return false;
        }
        state.active = lowFrequency > 0.0f || highFrequency > 0.0f;
        state.timed = state.active && seconds > 0.0;
        state.until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
        return true;
    }

    void Rumble::Stop(int gamepad)
    {
        if (gamepad == AnyGamepad)
        {
            gamepad = Gamepads::LastUsed().value_or(AnyGamepad);
        }
        if (gamepad < 0 || gamepad >= MaxGamepads)
        {
            return;
        }
        State &state = States()[gamepad];
        if (state.active)
        {
            Output().Set(gamepad, 0.0f, 0.0f);
        }
        state = {};
    }

    void Rumble::StopAll()
    {
        for (int i = 0; i < MaxGamepads; ++i)
        {
            Stop(i);
        }
    }

    void Rumble::GamepadsChanged()
    {
        Output().GamepadsChanged();
    }

    void Rumble::Update(const Clock::time_point now)
    {
        for (int i = 0; i < MaxGamepads; ++i)
        {
            const State &state = States()[i];
            if (state.active && state.timed && now >= state.until)
            {
                Stop(i);
            }
        }
    }

    bool Rumble::IsActive(const int gamepad)
    {
        return gamepad >= 0 && gamepad < MaxGamepads && States()[gamepad].active;
    }
}

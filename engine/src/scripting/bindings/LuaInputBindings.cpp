#include "engine/scripting/bindings/LuaBindings.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/input/ActionMap.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/Window.hpp"
#include "engine/Application.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/input/Mouse.hpp"
#include "engine/input/Keyboard.hpp"
#include "engine/input/Touchscreen.hpp"
#include "engine/input/Rumble.hpp"
#include "engine/input/Gamepads.hpp"
#include "engine/Logger.hpp"
#include "engine/scripting/LuaJson.hpp"
#include "engine/scripting/ScriptCallback.hpp"

#include <format>
#include <stdexcept>

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        // The gamepad an optional argument names: a slot, "any" (the one used last), or slot 0 without one
        int GamepadArgument(const sol::object &gamepad, const char *function)
        {
            if (!gamepad.valid() || gamepad.is<sol::lua_nil_t>())
            {
                return 0;
            }
            if (gamepad.get_type() == sol::type::string && gamepad.as<std::string>() == "any")
            {
                return Input::AnyGamepad;
            }
            if (gamepad.get_type() == sol::type::number && gamepad.is<int>())
            {
                // Below 0 is no slot, and must not pass for AnyGamepad
                const int id = gamepad.as<int>();
                return id >= 0 ? id : Input::MaxGamepads;
            }
            throw std::runtime_error(std::format("{}: the gamepad is a slot number or \"any\"", function));
        }

        // Input.GetKey/GetKeyDown/GetKeyUp: which 0 = held, 1 = went down this frame, 2 = went up this frame
        bool KeyState(const std::string &name, const char *function, const int which)
        {
            const auto key = Input::Keyboard::KeyFromName(name);
            if (!key)
            {
                throw std::runtime_error(std::format("{}: '{}' is not a key name", function, name));
            }
            const auto *keyboard = Input::Keyboard::Get();
            if (keyboard == nullptr)
            {
                return false;
            }
            return which == 0 ? keyboard->GetKey(*key) : which == 1 ? keyboard->GetKeyDown(*key) : keyboard->GetKeyUp(*key);
        }

        // Maps and actions reach Lua as handles: a map can be replaced or reloaded and an action replaced or
        // removed, while a script may keep either for longer than that
        sol::optional<ActionMapRef> MapRefOrNil(Input::ActionMap *map)
        {
            if (!map)
            {
                return sol::nullopt;
            }
            return ActionMapRef(*map);
        }

        sol::optional<InputActionRef> FindAction(const ActionMapRef &map, const std::string &actionName)
        {
            Input::ActionMap *actionMap = map.Pin();
            try
            {
                return InputActionRef((*actionMap)[actionName]);
            }
            catch (const std::out_of_range &)
            {
                return sol::nullopt; // no action by that name
            }
        }
    }

    void BindInput(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();

        // ===== ActionPhase Enum =====
        lua.new_enum(
            "ActionPhase",
            "Waiting", Input::ActionPhase::Waiting,
            "Started", Input::ActionPhase::Started,
            "Performed", Input::ActionPhase::Performed,
            "Cancelled", Input::ActionPhase::Cancelled
        );

        // ===== InputValue =====
        lua.new_usertype<Input::InputValue>(
            "InputValue",
            sol::no_constructor,

            "GetBool", &Input::InputValue::asBool,
            "GetFloat", &Input::InputValue::asFloat,
            "GetVector2", &Input::InputValue::asVector2
        );

        // A plain pointer: the Mouse lives as long as the window's input system, i.e. until shutdown
        lua.new_usertype<Input::Mouse>(
            "Mouse",
            sol::no_constructor,
            "GetScrollDelta", &Input::Mouse::GetScrollDelta,
            "GetPosition", &Input::Mouse::GetPosition,
            "GetPositionDelta", &Input::Mouse::GetPositionDelta,
            // Buttons 0..7 (0 left, 1 right, 2 middle), as sampled at the start of the frame
            "GetButton", [](const Input::Mouse &mouse, const int button) { return mouse.GetButton(button); },
            "GetButtonDown", [](const Input::Mouse &mouse, const int button) { return mouse.GetButtonDown(button); },
            "GetButtonUp", [](const Input::Mouse &mouse, const int button) { return mouse.GetButtonUp(button); },
            // Cursor modes (issue #556; docs/input.html#cursor-modes): "Normal", "Hidden" or "Locked"
            "SetCursorMode", [](Input::Mouse &mouse, const std::string &name)
            {
                const auto mode = Input::Mouse::ParseCursorMode(name);
                if (!mode)
                {
                    throw std::runtime_error(std::format(
                        "Mouse:SetCursorMode: '{}' is not a cursor mode (Normal, Hidden or Locked)", name));
                }
                mouse.SetCursorMode(*mode);
            },
            "GetCursorMode", [](const Input::Mouse &mouse)
            {
                return std::string(Input::Mouse::CursorModeName(mouse.GetCursorMode()));
            },
            "IsCursorLocked", &Input::Mouse::IsCursorLocked,
            "SetCursorVisible", &Input::Mouse::SetCursorVisible,
            "IsCursorVisible", &Input::Mouse::IsCursorVisible,
            "SetRawMotion", &Input::Mouse::SetRawMotion,
            "GetRawMotion", &Input::Mouse::GetRawMotion
        );

        lua["Mouse"] = lua.create_table_with(
            "Get", []() -> Input::Mouse*
            {
                return Input::Mouse::Get();
            }
        );

        // ===== InputAction =====
        InputActionRef::s_luaName = "InputAction";
        lua.new_usertype<InputActionRef>(
            "InputAction",
            sol::no_constructor,
            sol::meta_function::equal_to, &SameRef<InputActionRef>,

            // False once the action is freed (replaced, removed, or its map replaced)
            "IsValid", [](const InputActionRef &action) { return action.IsValid(); },

            // Phase queries
            "GetPhase", Forward<InputActionRef, &Input::InputAction::GetPhase>(),
            "WasStarted", Forward<InputActionRef, &Input::InputAction::WasStarted>(),
            "WasPerformed", Forward<InputActionRef, &Input::InputAction::WasPerformed>(),
            "WasCancelled", Forward<InputActionRef, &Input::InputAction::WasCancelled>(),
            "WasReleased", Forward<InputActionRef, &Input::InputAction::WasReleased>(),
            "IsActive", Forward<InputActionRef, &Input::InputAction::IsActive>(),

            // Value queries
            "GetVector2Value", Forward<InputActionRef, &Input::InputAction::GetVector2Value>(),
            "GetBoolValue", Forward<InputActionRef, &Input::InputAction::GetBoolValue>(),
            "GetFloatValue", Forward<InputActionRef, &Input::InputAction::GetFloatValue>(),

            // State
            "GetDisabled", Forward<InputActionRef, &Input::InputAction::GetDisabled>(),
            "SetDisabled", Forward<InputActionRef, &Input::InputAction::SetDisabled>(),
            "GetName", Forward<InputActionRef, &Input::InputAction::GetName>(),

            // Event subscription (returns subscription ID for unsubscribe)
            // A subscription made by a component script stops firing when that component is destroyed. The
            // event lives on the action, so its subscriptions go when the action is freed.
            "Subscribe", [](const InputActionRef &action, sol::main_protected_function callback) -> size_t
            {
                return action.Pin()->GetOnStateChanged() += MakeScriptCallback<Input::InputAction&>(
                    std::move(callback), "InputAction");
            },

            "Unsubscribe", [](const InputActionRef &action, size_t id)
            {
                action.Pin()->GetOnStateChanged() -= id;
            },

            // The action itself, which has the event's Subscribe/Unsubscribe (this used to return a reference
            // to the event, which dangled once the action was freed)
            "OnStateChanged", [](const InputActionRef &action)
            {
                static_cast<void>(action.Pin()); // an error once the action is gone, like any other method
                return action;
            }
        );

        // ===== ActionMap =====
        ActionMapRef::s_luaName = "ActionMap";
        lua.new_usertype<ActionMapRef>(
            "ActionMap",
            sol::no_constructor,
            sol::meta_function::equal_to, &SameRef<ActionMapRef>,

            // False once the map is freed (replaced, e.g. by Input.CreateActionMap with its name)
            "IsValid", [](const ActionMapRef &map) { return map.IsValid(); },

            // Access actions (nil for an unknown name)
            "Get", &FindAction,

            // Operator[] support
            sol::meta_function::index, &FindAction,

            // State
            "disabled", sol::property(
                [](const ActionMapRef &map) { return map.Pin()->disabled; },
                [](const ActionMapRef &map, const bool disabled) { map.Pin()->disabled = disabled; }
            ),
            "name", sol::property([](const ActionMapRef &map) { return map.Pin()->name; })
        );

        // ===== Input Global =====
        lua["Input"] = lua.create_table_with(
            "GetActionMap", [](const std::string &mapName) -> sol::optional<ActionMapRef>
            {
                auto *app = &Application::GetInstance();
                if (!app) return sol::nullopt;

                auto *inputSystem = app->GetWindow().GetInputSystem();
                if (!inputSystem) return sol::nullopt;

                return MapRefOrNil(inputSystem->GetActionMap(mapName));
            },

            "LoadActionMap", [](const std::string &mapName) -> sol::optional<ActionMapRef>
            {
                auto *app = &Application::GetInstance();
                if (!app) return sol::nullopt;

                auto *inputSystem = app->GetWindow().GetInputSystem();
                if (!inputSystem) return sol::nullopt;

                return MapRefOrNil(inputSystem->LoadActionMap(mapName));
            },

            // Input.CreateActionMap("Main Controls", {
            //     ["Move"] = { { type = "Vector2Composite", up = "W", down = "S", left = "A", right = "D" } },
            //     ["Quit"] = { { type = "KeyboardButton", key = "Escape" } },
            // })
            // Binding fields and enum names match the action map JSON format. Returns nil without a window.
            // Handles to a map it replaces become invalid.
            "CreateActionMap", [](const std::string &mapName, const sol::table &actions) -> sol::optional<ActionMapRef>
            {
                auto *inputSystem = Application::GetInstance().GetWindow().GetInputSystem();
                if (!inputSystem)
                {
                    Logger::Warn(std::format("Input.CreateActionMap('{}'): no input system (no window)", mapName));
                    return sol::nullopt;
                }

                return MapRefOrNil(inputSystem->CreateActionMapFromJson(mapName, ActionMapJsonFromLua(actions)));
            },

            // Unity's Input.mousePosition/GetMouseButton*: window coordinates (top-left origin, y down) and
            // buttons 0..7; (0, 0) and false without a mouse (no window)
            "GetMousePosition", []() -> Math::Vector2
            {
                const auto *mouse = Input::Mouse::Get();
                return mouse ? mouse->GetPosition() : Math::Vector2(0.0f, 0.0f);
            },
            "GetMouseButton", [](const int button)
            {
                const auto *mouse = Input::Mouse::Get();
                return mouse != nullptr && mouse->GetButton(button);
            },
            "GetMouseButtonDown", [](const int button)
            {
                const auto *mouse = Input::Mouse::Get();
                return mouse != nullptr && mouse->GetButtonDown(button);
            },
            "GetMouseButtonUp", [](const int button)
            {
                const auto *mouse = Input::Mouse::Get();
                return mouse != nullptr && mouse->GetButtonUp(button);
            },
            // Raw keys by their action-map names ("A", "Space", "LeftShift", "Enter", "Key1", "Up"): held this frame,
            // pressed this frame, released this frame. False without a window. An unknown name is a Lua error.
            "GetKey", [](const std::string &name) { return KeyState(name, "Input.GetKey", 0); },
            "GetKeyDown", [](const std::string &name) { return KeyState(name, "Input.GetKeyDown", 1); },
            "GetKeyUp", [](const std::string &name) { return KeyState(name, "Input.GetKeyUp", 2); },
            // The characters typed since the previous frame, as UTF-8 ("" when none or without a window)
            "GetTypedText", []() -> std::string
            {
                const auto *keyboard = Input::Keyboard::Get();
                return keyboard ? keyboard->GetTypedText() : std::string();
            },
            // Unity's Input.touchCount / Input.GetTouch: this frame's touches (Touchscreen), 1-based here
            "GetTouchCount", []() { return static_cast<int>(Input::Touchscreen::Get().GetTouchCount()); },
            "GetTouch", [](const int index, const sol::this_state state) -> sol::object
            {
                const auto &touches = Input::Touchscreen::Get().GetTouches();
                if (index < 1 || static_cast<std::size_t>(index) > touches.size())
                {
                    return sol::make_object(state, sol::lua_nil);
                }
                const Input::Touch &t = touches[static_cast<std::size_t>(index - 1)];
                sol::state_view lua(state);
                return sol::make_object(state, lua.create_table_with(
                    "id", t.id, "x", t.position.x, "y", t.position.y,
                    "phase", std::string(Input::TouchPhaseName(t.phase))));
            },
            // Gamepad.SetMotorSpeeds: low- and high-frequency motors 0..1 for `seconds` of real time (0 or nil: until
            // StopGamepadRumble) on gamepad `gamepad` (default 0; "any": the one used last). False when there is no
            // rumble there
            "SetGamepadRumble", [](const float low, const float high, const sol::optional<double> seconds,
                                   const sol::object &gamepad)
            {
                return Input::Rumble::Start(GamepadArgument(gamepad, "Input.SetGamepadRumble"), low, high,
                                            seconds.value_or(0.0));
            },
            // Stops gamepad `gamepad`'s rumble, or every gamepad's without an argument
            "StopGamepadRumble", [](const sol::object &gamepad)
            {
                if (gamepad.valid() && !gamepad.is<sol::lua_nil_t>())
                {
                    Input::Rumble::Stop(GamepadArgument(gamepad, "Input.StopGamepadRumble"));
                }
                else
                {
                    Input::Rumble::StopAll();
                }
            },
            // The gamepads plugged in now, by slot: { id, name, mapped, type }. id is a binding's gamepadId
            "GetConnectedGamepads", [](const sol::this_state state)
            {
                sol::state_view lua(state);
                sol::table list = lua.create_table();
                int n = 0;
                for (const auto &pad : Input::InputSystem::GetConnectedGamepads())
                {
                    list[++n] = lua.create_table_with(
                        "id", pad.gamepadId, "name", pad.deviceName, "mapped", pad.mapped,
                        "type", std::string(Input::GamepadTypeName(pad.type)));
                }
                return list;
            },
            // The slot of the gamepad used last, which is what gamepadId = "any" reads; nil until one is used
            "GetLastUsedGamepad", []() -> sol::optional<int>
            {
                const auto last = Input::Gamepads::LastUsed();
                return last ? sol::optional<int>(*last) : sol::nullopt;
            },
            // Whether the pointer is over a UI element (PointerDispatcher::IsPointerOverUI)
            "IsPointerOverUI", []()
            {
                return Application::GetInstance().GetPointerDispatcher().IsPointerOverUI();
            }
        );
    }
}

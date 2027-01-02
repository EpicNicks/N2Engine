#pragma once

#include <cstdint>
#include <exception>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

#include <sol/sol.hpp>

#include "engine/Logger.hpp"
#include "engine/scripting/LuaHandles.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting
{
    /// Marks which script's code is running. LuaComponent opens one around each call into its script,
    /// so callbacks that script registers (e.g. InputAction:Subscribe in OnAttach) can be tied to it.
    class ScriptLifetimeScope
    {
    public:
        /// @param lifetime true while the owning component exists; set to false when it's destroyed
        explicit ScriptLifetimeScope(std::shared_ptr<const bool> lifetime);
        ~ScriptLifetimeScope();

        ScriptLifetimeScope(const ScriptLifetimeScope &) = delete;
        ScriptLifetimeScope &operator=(const ScriptLifetimeScope &) = delete;

        /// The running script's lifetime flag, or null when no component script is running
        /// (e.g. a scene setup script)
        static std::shared_ptr<const bool> Current();

    private:
        std::shared_ptr<const bool> _previous;
    };

    namespace Detail
    {
        // Class-type arguments go to Lua by reference, so scripts see the live object, not a copy
        template <typename T>
        decltype(auto) ToLuaArg(T &value)
        {
            if constexpr (std::is_class_v<T>)
            {
                return std::ref(value);
            }
            else
            {
                return value;
            }
        }

        // Except GameObjects: a handle, since the script may keep it after the event
        inline GameObjectRef ToLuaArg(GameObject &gameObject)
        {
            return GameObjectRef(gameObject);
        }

        // And InputActions (an action's event passes the action): it can be replaced or removed later
        InputActionRef ToLuaArg(Input::InputAction &action);
    }

    enum class ScriptCallResult : std::uint8_t
    {
        Ok,
        Failed,
        OutOfLimits ///< of instructions or memory: calling it again would only fail again
    };

    /// Calls a Lua function that C++ kept, from outside Lua: an entry of its own, with a budget of its own (LuaBudgetScope). An
    /// error is logged, with `eventName` in front, and never thrown.
    /// A function that C++ keeps is a sol::main_protected_function: sol calls a plain protected_function on the thread it
    /// was made in, and a coroutine's can be collected long before the callback is called.
    template <typename... LuaArgs>
    ScriptCallResult CallScriptFunction(const sol::main_protected_function &callback, const std::string &eventName, LuaArgs &&...args)
    {
        Profiling::NameId profilerName = 0;
        if (Profiling::IsRecording() && callback.valid())
        {
            callback.push();
            profilerName = ScriptProfile::NameOfFunction(callback.lua_state(), -1, eventName);
            lua_pop(callback.lua_state(), 1);
        }
        const Profiling::Scope profile(profilerName);
        const LuaBudgetScope budget;
        const std::uint64_t panicsBefore = LuaRuntime::Instance().PanicCount();
        std::string message;
        try
        {
            const sol::protected_function_result result = callback(std::forward<LuaArgs>(args)...);
            if (result.valid())
            {
                return ScriptCallResult::Ok;
            }
            // The budget error from the runtime's state when it is spent (the scope above is still open), a
            // memory error from the call's status, not from an error object that can be displaced, and the text
            // read without converting (ErrorText)
            message = LuaRuntime::Instance().LimitAwareError(LuaRuntime::ErrorText(result),
                                                             result.status() == sol::call_status::memory);
        }
        catch (const std::exception &e)
        {
            // sol pushes the arguments (a handle is a userdata) before its protected call: at the memory cap that
            // allocation fails down the panic path, and sol throws. It must not leave into the caller.
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            message = LuaRuntime::Instance().LimitAwareError(e.what());
        }
        catch (...)
        {
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            message = LuaRuntime::Instance().LimitAwareError("unknown error");
        }

        if (LuaRuntime::IsLimitError(message))
        {
            Logger::Error(std::format("{} callback aborted: {}. It is switched off.", eventName, message));
            return ScriptCallResult::OutOfLimits;
        }
        Logger::Error(std::format("{} callback error: {}", eventName, message));
        return ScriptCallResult::Failed;
    }

    /// Wraps a Lua function for storage in a C++ event. If a component script registered it, the
    /// callback is skipped once that component is destroyed, instead of running with freed
    /// `self.component`/`self.gameObject`. Errors are logged, never thrown into the event dispatch.
    /// Each call is an entry into Lua with a budget of its own (LuaBudgetScope). A callback that runs out of
    /// instructions or memory is logged once and then switched off, so it can't burn the budget on every event.
    template <typename... Args>
    std::function<void(Args...)> MakeScriptCallback(sol::main_protected_function callback, std::string eventName)
    {
        // Shared, so the event's copies of this std::function (EventHandler copies its callbacks for each dispatch)
        // copy a pointer: copying a sol function makes two registry references, allocations outside any
        // protected call that could fail at the memory cap before the try below is reached
        return [callback = std::make_shared<sol::main_protected_function>(std::move(callback)),
                owner = ScriptLifetimeScope::Current(),
                eventName = std::move(eventName), faulted = std::make_shared<bool>(false)](Args... args)
        {
            if ((owner && !*owner) || *faulted)
            {
                return; // the script that subscribed belongs to a destroyed component, or the callback was switched off
            }

            if (CallScriptFunction(*callback, eventName, Detail::ToLuaArg(args)...) == ScriptCallResult::OutOfLimits)
            {
                *faulted = true;
            }
        };
    }
}

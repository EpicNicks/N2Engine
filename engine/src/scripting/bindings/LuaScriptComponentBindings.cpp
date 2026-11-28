#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaJson.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/ScriptCoroutine.hpp"

namespace N2Engine::Scripting::Bindings
{
    void BindScriptComponents(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();

        using LuaComponentRef = ComponentRef<LuaComponent>;
        BindComponentType<LuaComponent>(
            lua, "LuaComponent",
            // Path to a script under the project's assets, e.g. "res://scripts/CameraController.lua"
            "SetScript", [](const LuaComponentRef &c, const std::string &path)
            {
                c.Pin()->SetScript(IO::ResourcePath(path));
            },
            "GetScriptPath", [](const LuaComponentRef &c) { return c.Pin()->GetScriptPath().ToString(); },
            "HasMissingScript", Forward<LuaComponentRef, &LuaComponent::HasMissingScript>(),
            // The component's field values (its scriptData) as a new Lua table, objects and arrays included, which are
            // not put on the script's `self`; a .prefab instance's values with its overrides applied. A copy: changing it
            // changes nothing. Nesting deeper than 100 is a Lua error.
            "GetScriptData", [](const LuaComponentRef &c, sol::this_state state)
            {
                return JsonToLua(c.Pin()->GetScriptData(), sol::state_view(state), JsonMaxDepth,
                                 "LuaComponent:GetScriptData");
            },
            // The script's instance table (its `self`), or nil when no script runs: how one script calls another's
            // functions. The same table each time; see GameObject:GetScript.
            "GetScript", [](const LuaComponentRef &c) -> sol::object
            {
                const sol::table &instance = c.Pin()->GetScriptInstance();
                if (!instance.valid())
                {
                    return sol::lua_nil;
                }
                return instance;
            },
            // Runs a function as a coroutine of this object (docs/coroutines.html#lua): StartCoroutine(fn, ...) passes the
            // extra values to fn; inside it coroutine.yield() waits a frame and coroutine.yield(seconds) waits that long.
            // Returns a ScriptCoroutine (Stop, IsRunning), or nil when none started (the object is inactive, or the script
            // is switched off). Stopped with the object, and by StopAllCoroutines.
            "StartCoroutine", [](const LuaComponentRef &c, const sol::variadic_args args) -> sol::object
            {
                lua_State *L = args.lua_state();
                const ScriptCoroutineHandle handle =
                    c.Pin()->StartScriptCoroutine(L, args.stack_index(), static_cast<int>(args.size()));
                if (!handle.IsRunning())
                {
                    return sol::lua_nil;
                }
                return sol::make_object(L, handle);
            },
            "StopAllCoroutines", [](const LuaComponentRef &c) { c.Pin()->StopAllScriptCoroutines(); }
        );

        lua.new_usertype<ScriptCoroutineHandle>("ScriptCoroutine", sol::no_constructor,
            "Stop", &ScriptCoroutineHandle::Stop,
            "IsRunning", &ScriptCoroutineHandle::IsRunning);

        // coroutine.yield(WaitForSecondsRealtime(s)) inside a StartCoroutine function waits s seconds of unscaled time
        // (issue #445; docs/coroutines.html#lua). The value is checked here, so the resume can trust it.
        lua.new_usertype<ScriptRealtimeWait>("WaitForSecondsRealtime",
            sol::call_constructor, sol::factories([](const double seconds)
            {
                if (!std::isfinite(seconds) || seconds < 0.0)
                {
                    throw std::runtime_error("WaitForSecondsRealtime: the wait must be a finite number of seconds >= 0");
                }
                return ScriptRealtimeWait{static_cast<float>(std::min(seconds, static_cast<double>(std::numeric_limits<float>::max())))};
            }),
            "seconds", sol::readonly(&ScriptRealtimeWait::seconds));
    }
}

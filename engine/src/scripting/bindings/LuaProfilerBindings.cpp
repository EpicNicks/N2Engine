#include <profiler/Profiler.hpp>
#include <sol/sol.hpp>

#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/ScriptProfile.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"

extern "C"
{
#include "n2gchook.h"
}

// Profiler.* (docs/profiler.html#lua). Plain Lua C functions: a script may call them thousands of times a frame, and a Lua
// error or a yield leaves them without passing through C++ frames. There is no function that reads a time, or says whether
// anything is recorded: a script cannot do something else because it is watched.
namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        // Upvalue 1 of each: a table from the names scripts gave to their ids. Upvalue 2 of Measure: the value whose
        // __close ends it.
        Profiling::NameId NameAt(lua_State *L, const int index)
        {
            lua_pushvalue(L, index);
            if (lua_rawget(L, lua_upvalueindex(1)) == LUA_TNUMBER)
            {
                const auto known = static_cast<Profiling::NameId>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                return known;
            }
            lua_pop(L, 1);
            std::size_t length = 0;
            const char *text = lua_tolstring(L, index, &length);
            const Profiling::NameId name = Profiling::RegisterName(Profiling::Category::User, {text, length});
            lua_pushvalue(L, index);
            lua_pushinteger(L, name);
            lua_rawset(L, lua_upvalueindex(1));
            return name;
        }

        // A string and nothing that turns into one: a number's text would be made anew for every call
        void CheckName(lua_State *L) { luaL_checktype(L, 1, LUA_TSTRING); }

        int Begin(lua_State *L)
        {
            CheckName(L);
            if (Profiling::IsRecording())
            {
                ScriptProfile::Begin(NameAt(L, 1));
            }
            return 0;
        }

        int End(lua_State *)
        {
            if (Profiling::IsRecording())
            {
                ScriptProfile::End();
            }
            return 0;
        }

        int Counter(lua_State *L)
        {
            CheckName(L);
            const lua_Number value = luaL_checknumber(L, 2);
            if (Profiling::IsRecording())
            {
                Profiling::Counter(NameAt(L, 1), value);
            }
            return 0;
        }

        // Everything above the first slot is a result
        int Measured(lua_State *L, int, lua_KContext) { return lua_gettop(L) - 1; }

        int CloseMeasure(lua_State *)
        {
            ScriptProfile::EndMeasure();
            return 0;
        }

        int Measure(lua_State *L)
        {
            CheckName(L);
            luaL_checktype(L, 2, LUA_TFUNCTION);
            const int arguments = lua_gettop(L) - 2;
            if (Profiling::IsRecording())
            {
                const Profiling::NameId name = NameAt(L, 1);
                lua_pushvalue(L, lua_upvalueindex(2));
                lua_replace(L, 1);
                ScriptProfile::BeginMeasure(name);
                // Closed however this function is left: a return, an error, a coroutine that is closed
                lua_toclose(L, 1);
            }
            lua_callk(L, arguments, LUA_MULTRET, 0, &Measured);
            return Measured(L, LUA_OK, 0);
        }

        void GarbageCollection(const int begins)
        {
            static constinit Profiling::ScopeName name{Profiling::Category::Lua, "Lua garbage collection"};
            static thread_local constinit Profiling::OpenScope open;
            if (begins != 0)
            {
                open = Profiling::IsRecording() ? Profiling::BeginScope(name.Id()) : Profiling::OpenScope{};
            }
            else if (open.session != 0)
            {
                Profiling::EndScope(open);
                open = {};
            }
        }
    }

    void BindProfiler(LuaRuntime &runtime)
    {
        if constexpr (Profiling::kRecorderBuilt)
        {
            n2lua_setgchook(&GarbageCollection);
        }
        lua_State *L = runtime.GetState();
        lua_createtable(L, 0, 4); // Profiler
        lua_newtable(L);          // the names
        for (const auto &[name, function] : {std::pair{"Begin", &Begin}, {"End", &End}, {"Counter", &Counter}})
        {
            lua_pushvalue(L, -1);
            lua_pushcclosure(L, function, 1);
            lua_setfield(L, -3, name);
        }
        lua_createtable(L, 0, 0); // what Measure closes
        lua_createtable(L, 0, 1);
        lua_pushcfunction(L, &CloseMeasure);
        lua_setfield(L, -2, "__close");
        lua_setmetatable(L, -2);
        lua_pushcclosure(L, &Measure, 2);
        lua_setfield(L, -2, "Measure");
        lua_setglobal(L, "Profiler");
    }
}

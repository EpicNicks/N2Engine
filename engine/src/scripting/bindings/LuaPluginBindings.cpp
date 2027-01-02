// Buffer (a flat numeric array in the Lua state's memory) and Plugins (the functions of the loaded native plugins), for
// issue #480 (docs/scripting-lua.html#native-plugins). Written against Lua's C interface, not sol: a buffer is one
// userdata, so its memory counts against the state's cap and making it takes no registry reference. A Lua error here can
// unwind with longjmp, so every function keeps only trivially destructible locals where it can raise one.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

#include <n2plugin.h>

#include "engine/plugins/PluginEvents.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/ScriptCallback.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        constexpr const char *kBufferType = "N2Buffer";
        /// The most bytes one buffer may hold (the state's memory cap, 256 MiB by default, usually stops it first)
        constexpr std::uint64_t kMaxBufferBytes = std::uint64_t{1} << 30;

        /// The head of a buffer's userdata; its elements follow it
        struct BufferHeader
        {
            std::uint64_t count;
            std::uint32_t element; // N2_ELEMENT_*
            std::uint32_t reserved;
        };
        static_assert(sizeof(BufferHeader) == 16, "the elements start 16 bytes in, aligned for a double");

        constexpr const char *kElementNames[] = {"f32", "f64", "i32", "u8"}; // by N2_ELEMENT_*

        std::size_t ElementSize(const std::uint32_t element)
        {
            switch (element)
            {
            case N2_ELEMENT_F64: return sizeof(double);
            case N2_ELEMENT_U8: return sizeof(std::uint8_t);
            default: return sizeof(float); // f32 and i32
            }
        }

        BufferHeader *CheckBuffer(lua_State *L, const int index)
        {
            return static_cast<BufferHeader *>(luaL_checkudata(L, index, kBufferType));
        }

        unsigned char *Elements(BufferHeader *buffer)
        {
            return reinterpret_cast<unsigned char *>(buffer + 1);
        }

        /// The 0-based position of the 1-based index argument; raises a Lua error outside the buffer
        std::size_t CheckPosition(lua_State *L, const BufferHeader *buffer, const int argument)
        {
            const lua_Integer index = luaL_checkinteger(L, argument);
            if (index < 1 || static_cast<std::uint64_t>(index) > buffer->count)
            {
                luaL_error(L, "Buffer: index %I is outside 1 to %I", index, static_cast<lua_Integer>(buffer->count));
            }
            return static_cast<std::size_t>(index - 1);
        }

        void PushElement(lua_State *L, BufferHeader *buffer, const std::size_t position)
        {
            const unsigned char *at = Elements(buffer) + position * ElementSize(buffer->element);
            switch (buffer->element)
            {
            case N2_ELEMENT_F32:
            {
                float value;
                std::memcpy(&value, at, sizeof value);
                lua_pushnumber(L, static_cast<lua_Number>(value));
                break;
            }
            case N2_ELEMENT_F64:
            {
                double value;
                std::memcpy(&value, at, sizeof value);
                lua_pushnumber(L, value);
                break;
            }
            case N2_ELEMENT_I32:
            {
                std::int32_t value;
                std::memcpy(&value, at, sizeof value);
                lua_pushinteger(L, value);
                break;
            }
            default:
                lua_pushinteger(L, *at);
                break;
            }
        }

        /// Writes the number at stack index `valueIndex` to an element; an i32 or u8 takes a whole number in its range
        void StoreElement(lua_State *L, BufferHeader *buffer, const std::size_t position, const int valueIndex)
        {
            unsigned char *at = Elements(buffer) + position * ElementSize(buffer->element);
            if (lua_type(L, valueIndex) != LUA_TNUMBER)
            {
                luaL_error(L, "Buffer: a %s value must be a number, not %s", kElementNames[buffer->element],
                           luaL_typename(L, valueIndex));
            }
            if (buffer->element == N2_ELEMENT_F32 || buffer->element == N2_ELEMENT_F64)
            {
                const double value = lua_tonumber(L, valueIndex);
                if (buffer->element == N2_ELEMENT_F64)
                {
                    std::memcpy(at, &value, sizeof value);
                    return;
                }
                // Past float's range becomes an infinity (a plain conversion would be undefined)
                constexpr double largest = std::numeric_limits<float>::max();
                const float narrow = value > largest ? std::numeric_limits<float>::infinity()
                                     : value < -largest ? -std::numeric_limits<float>::infinity()
                                                        : static_cast<float>(value);
                std::memcpy(at, &narrow, sizeof narrow);
                return;
            }
            int whole = 0;
            const lua_Integer value = lua_tointegerx(L, valueIndex, &whole);
            const lua_Integer low = buffer->element == N2_ELEMENT_I32 ? std::numeric_limits<std::int32_t>::min() : 0;
            const lua_Integer high = buffer->element == N2_ELEMENT_I32 ? std::numeric_limits<std::int32_t>::max() : 255;
            if (whole == 0 || value < low || value > high)
            {
                luaL_error(L, "Buffer: a %s value must be a whole number from %I to %I", kElementNames[buffer->element], low,
                           high);
            }
            if (buffer->element == N2_ELEMENT_I32)
            {
                const auto narrow = static_cast<std::int32_t>(value);
                std::memcpy(at, &narrow, sizeof narrow);
                return;
            }
            *at = static_cast<unsigned char>(value);
        }

        /// Buffer.New(type, count): a zero-filled buffer
        int BufferNew(lua_State *L)
        {
            const char *name = luaL_checkstring(L, 1);
            std::uint32_t element = 4;
            for (std::uint32_t i = 0; i < 4; ++i)
            {
                if (std::strcmp(name, kElementNames[i]) == 0)
                {
                    element = i;
                }
            }
            if (element == 4)
            {
                return luaL_error(L, "Buffer.New: unknown type '%s'. Expected f32, f64, i32 or u8", name);
            }
            const lua_Integer count = luaL_checkinteger(L, 2);
            if (count < 0 || static_cast<std::uint64_t>(count) > kMaxBufferBytes / ElementSize(element))
            {
                return luaL_error(L, "Buffer.New: the count must be from 0 to %I for %s",
                                  static_cast<lua_Integer>(kMaxBufferBytes / ElementSize(element)), name);
            }
            const std::size_t bytes = static_cast<std::size_t>(count) * ElementSize(element);
            auto *buffer = static_cast<BufferHeader *>(lua_newuserdatauv(L, sizeof(BufferHeader) + bytes, 0));
            buffer->count = static_cast<std::uint64_t>(count);
            buffer->element = element;
            buffer->reserved = 0;
            std::memset(Elements(buffer), 0, bytes);
            luaL_setmetatable(L, kBufferType);
            return 1;
        }

        int BufferGet(lua_State *L)
        {
            BufferHeader *buffer = CheckBuffer(L, 1);
            PushElement(L, buffer, CheckPosition(L, buffer, 2));
            return 1;
        }

        int BufferSet(lua_State *L)
        {
            BufferHeader *buffer = CheckBuffer(L, 1);
            StoreElement(L, buffer, CheckPosition(L, buffer, 2), 3);
            return 0;
        }

        int BufferFill(lua_State *L)
        {
            BufferHeader *buffer = CheckBuffer(L, 1);
            luaL_checkany(L, 2);
            for (std::uint64_t i = 0; i < buffer->count; ++i)
            {
                StoreElement(L, buffer, static_cast<std::size_t>(i), 2);
            }
            return 0;
        }

        /// b:FromTable(t): the buffer's elements from an array of exactly as many numbers
        int BufferFromTable(lua_State *L)
        {
            BufferHeader *buffer = CheckBuffer(L, 1);
            luaL_checktype(L, 2, LUA_TTABLE);
            if (lua_rawlen(L, 2) != buffer->count)
            {
                return luaL_error(L, "Buffer:FromTable: the table has %I elements and the buffer %I",
                                  static_cast<lua_Integer>(lua_rawlen(L, 2)), static_cast<lua_Integer>(buffer->count));
            }
            for (std::uint64_t i = 0; i < buffer->count; ++i)
            {
                lua_rawgeti(L, 2, static_cast<lua_Integer>(i + 1));
                StoreElement(L, buffer, static_cast<std::size_t>(i), -1);
                lua_pop(L, 1);
            }
            return 0;
        }

        int BufferToTable(lua_State *L)
        {
            BufferHeader *buffer = CheckBuffer(L, 1);
            const std::uint64_t hint = buffer->count < 1000000 ? buffer->count : 1000000;
            lua_createtable(L, static_cast<int>(hint), 0);
            for (std::uint64_t i = 0; i < buffer->count; ++i)
            {
                PushElement(L, buffer, static_cast<std::size_t>(i));
                lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
            }
            return 1;
        }

        int BufferTypeName(lua_State *L)
        {
            lua_pushstring(L, kElementNames[CheckBuffer(L, 1)->element]);
            return 1;
        }

        int BufferLength(lua_State *L)
        {
            lua_pushinteger(L, static_cast<lua_Integer>(CheckBuffer(L, 1)->count));
            return 1;
        }

        /// A registered function as Lua calls it. Upvalues: the PluginFunction, and "plugin.function" for errors
        int CallPluginFunction(lua_State *L)
        {
            const auto *function = static_cast<const Plugins::PluginFunction *>(lua_touserdata(L, lua_upvalueindex(1)));
            const char *label = lua_tostring(L, lua_upvalueindex(2));
            const int count = lua_gettop(L);
            if (count > static_cast<int>(N2_PLUGIN_MAX_ARGUMENTS))
            {
                return luaL_error(L, "%s: at most %d arguments", label, static_cast<int>(N2_PLUGIN_MAX_ARGUMENTS));
            }
            n2_value arguments[N2_PLUGIN_MAX_ARGUMENTS];
            std::memset(arguments, 0, sizeof arguments);
            for (int i = 0; i < count; ++i)
            {
                const int index = i + 1;
                n2_value &value = arguments[i];
                switch (lua_type(L, index))
                {
                case LUA_TNIL:
                    value.type = N2_TYPE_NIL;
                    break;
                case LUA_TBOOLEAN:
                    value.type = N2_TYPE_BOOL;
                    value.as.boolean = lua_toboolean(L, index);
                    break;
                case LUA_TNUMBER:
                    if (lua_isinteger(L, index))
                    {
                        value.type = N2_TYPE_INT;
                        value.as.integer = lua_tointeger(L, index);
                    }
                    else
                    {
                        value.type = N2_TYPE_NUMBER;
                        value.as.number = lua_tonumber(L, index);
                    }
                    break;
                default:
                {
                    auto *buffer = static_cast<BufferHeader *>(luaL_testudata(L, index, kBufferType));
                    if (buffer == nullptr)
                    {
                        return luaL_error(L, "%s: argument %d is a %s; a plugin takes nil, booleans, numbers and Buffers",
                                          label, index, luaL_typename(L, index));
                    }
                    value.type = N2_TYPE_BUFFER;
                    value.as.buffer.data = Elements(buffer);
                    value.as.buffer.count = buffer->count;
                    value.as.buffer.element = buffer->element;
                    break;
                }
                }
            }

            n2_value result;
            std::memset(&result, 0, sizeof result);
            char error[N2_PLUGIN_ERROR_CAPACITY];
            error[0] = '\0';
            // The arguments stay on the stack, so their buffers live through the call
            const int code = function->function(function->user, arguments, static_cast<std::uint32_t>(count), &result, error,
                                                N2_PLUGIN_ERROR_CAPACITY);
            if (code != 0)
            {
                error[N2_PLUGIN_ERROR_CAPACITY - 1] = '\0';
                return luaL_error(L, "%s: %s", label, error[0] != '\0' ? error : "the function failed");
            }
            switch (result.type)
            {
            case N2_TYPE_NIL:
                lua_pushnil(L);
                break;
            case N2_TYPE_BOOL:
                lua_pushboolean(L, result.as.boolean != 0);
                break;
            case N2_TYPE_INT:
                lua_pushinteger(L, static_cast<lua_Integer>(result.as.integer));
                break;
            case N2_TYPE_NUMBER:
                lua_pushnumber(L, result.as.number);
                break;
            default:
                return luaL_error(L, "%s: the function returned a value of an unsupported type", label);
            }
            return 1;
        }

        /// The plugin a name argument means, or null
        const Plugins::Plugin *PluginArgument(lua_State *L)
        {
            std::size_t length = 0;
            const char *name = luaL_checklstring(L, 1, &length);
            return Plugins::PluginRegistry::Instance().Find(std::string_view(name, length));
        }

        /// plugin:On(event, function(data) ... end): calls the function for each event of that name the plugin posts, until
        /// plugin:Off(id) or the script's component is gone. Upvalue: the Plugin
        int PluginOn(lua_State *L)
        {
            const auto *plugin = static_cast<const Plugins::Plugin *>(lua_touserdata(L, lua_upvalueindex(1)));
            std::size_t length = 0;
            const char *text = luaL_checklstring(L, 2, &length);
            luaL_checktype(L, 3, LUA_TFUNCTION);
            if (!Plugins::PluginRegistry::IsFunctionName(std::string_view(text, length)))
            {
                return luaL_error(L, "On: an event's name is letters, digits and '_' (not first a digit), at most 64");
            }
            // Two free places in the registry, for the function and the error handler sol keeps with it: running out of
            // memory for them is a Lua error, which must come here and not between the objects below
            int places[2];
            for (int &place : places)
            {
                lua_pushvalue(L, 3);
                place = luaL_ref(L, LUA_REGISTRYINDEX);
            }
            for (const int place : places)
            {
                luaL_unref(L, LUA_REGISTRYINDEX, place);
            }
            // sol keeps the state it makes a function with. A coroutine's ends before the subscription does, so it is the
            // main one's: the function goes there
            lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD);
            lua_State *main = lua_tothread(L, -1);
            lua_pop(L, 1);
            if (lua_checkstack(main, LUA_MINSTACK) == 0)
            {
                return luaL_error(L, "On: out of memory");
            }
            lua_pushvalue(L, 3);
            lua_xmove(L, main, 1); // nothing when L is the main one
            std::uint64_t id = 0;
            bool made = false;
            // Nothing may be thrown through Lua's C code, and no Lua error may skip a destructor here
            try
            {
                const std::string name(text, length);
                // What the callback subscribes or starts belongs to the same script
                const std::shared_ptr<const bool> owner = ScriptLifetimeScope::Current();
                const auto function = std::make_shared<sol::main_protected_function>(main, -1);
                const auto ended = std::make_shared<bool>(false);
                id = Plugins::PluginEvents::Subscribe(
                    plugin, name,
                    [function, owner, ended, label = plugin->name + "." + name](const std::string_view data)
                    {
                        const ScriptLifetimeScope scope(owner);
                        // Out of its limits, it would only be so again
                        *ended = CallScriptFunction(*function, label, data) == ScriptCallResult::OutOfLimits;
                    },
                    [owner, ended] { return !*ended && (!owner || *owner); });
                made = true;
            }
            catch (...)
            {
            }
            lua_pop(main, 1);
            if (!made)
            {
                return luaL_error(L, "On: out of memory");
            }
            lua_pushinteger(L, static_cast<lua_Integer>(id));
            return 1;
        }

        /// plugin:Off(id): whether there was such a subscription
        int PluginOff(lua_State *L)
        {
            const auto *plugin = static_cast<const Plugins::Plugin *>(lua_touserdata(L, lua_upvalueindex(1)));
            const lua_Integer id = luaL_checkinteger(L, 2);
            lua_pushboolean(L, id > 0 && Plugins::PluginEvents::Unsubscribe(plugin, static_cast<std::uint64_t>(id)));
            return 1;
        }

        /// Plugins.Get(name): a new table of the plugin's functions, or nil when it is not loaded. On and Off are behind it,
        /// so a function of the plugin's own with one of those names is the one a script gets
        int PluginsGet(lua_State *L)
        {
            const Plugins::Plugin *plugin = PluginArgument(L);
            if (plugin == nullptr)
            {
                lua_pushnil(L);
                return 1;
            }
            lua_createtable(L, 0, static_cast<int>(plugin->functions.size()));
            for (const Plugins::PluginFunction &function : plugin->functions)
            {
                lua_pushlightuserdata(L, const_cast<Plugins::PluginFunction *>(&function));
                lua_pushfstring(L, "%s.%s", plugin->name.c_str(), function.name.c_str());
                lua_pushcclosure(L, &CallPluginFunction, 2);
                lua_setfield(L, -2, function.name.c_str());
            }
            lua_createtable(L, 0, 2);
            lua_createtable(L, 0, 2);
            lua_pushlightuserdata(L, const_cast<Plugins::Plugin *>(plugin));
            lua_pushcclosure(L, &PluginOn, 1);
            lua_setfield(L, -2, "On");
            lua_pushlightuserdata(L, const_cast<Plugins::Plugin *>(plugin));
            lua_pushcclosure(L, &PluginOff, 1);
            lua_setfield(L, -2, "Off");
            lua_setfield(L, -2, "__index");
            lua_setmetatable(L, -2);
            return 1;
        }

        int PluginsIsLoaded(lua_State *L)
        {
            lua_pushboolean(L, PluginArgument(L) != nullptr);
            return 1;
        }
    }

    void BindPlugins(LuaRuntime &runtime)
    {
        lua_State *L = runtime.GetState().lua_state();

        static constexpr luaL_Reg methods[] = {
            {"Get", &BufferGet},           {"Set", &BufferSet},         {"Fill", &BufferFill},
            {"FromTable", &BufferFromTable}, {"ToTable", &BufferToTable}, {"Type", &BufferTypeName},
            {nullptr, nullptr}};
        luaL_newmetatable(L, kBufferType);
        luaL_newlib(L, methods);
        lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, &BufferLength);
        lua_setfield(L, -2, "__len");
        // getmetatable gives scripts this instead of the table, so they can't change what every buffer does
        lua_pushliteral(L, "Buffer");
        lua_setfield(L, -2, "__metatable");
        lua_pop(L, 1);

        lua_createtable(L, 0, 1);
        lua_pushcfunction(L, &BufferNew);
        lua_setfield(L, -2, "New");
        lua_setglobal(L, "Buffer");

        lua_createtable(L, 0, 2);
        lua_pushcfunction(L, &PluginsGet);
        lua_setfield(L, -2, "Get");
        lua_pushcfunction(L, &PluginsIsLoaded);
        lua_setfield(L, -2, "IsLoaded");
        lua_setglobal(L, "Plugins");
    }
}

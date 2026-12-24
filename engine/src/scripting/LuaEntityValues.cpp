#include "LuaEntityValues.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <math/Quaternion.hpp>
#include <math/UUID.hpp>
#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <math/Vector4.hpp>

#include "engine/common/Color.hpp"
#include "engine/io/AssetIds.hpp"

namespace N2Engine::Scripting
{
    using ECS::FieldKind;

    lua_Integer EntityToLua(const ECS::Entity entity)
    {
        return static_cast<lua_Integer>(static_cast<std::uint64_t>(entity.generation) << 32 | entity.slot);
    }

    ECS::Entity EntityFromLua(const lua_Integer value)
    {
        const auto bits = static_cast<std::uint64_t>(value);
        return {static_cast<std::uint32_t>(bits), static_cast<std::uint32_t>(bits >> 32)};
    }

    namespace
    {
        const char kWithoutAssets = 0; // its address is the registry key

        /// No exception may cross Lua's own frames, which call this
        bool ReadAsset(lua_State *L, const int index, std::byte *field) noexcept
        {
            if (lua_type(L, index) != LUA_TSTRING)
            {
                return false;
            }
            try
            {
                std::size_t length = 0;
                const char *const chars = lua_tolstring(L, index, &length);
                const std::string text(chars, length);
                const bool withoutAssets = lua_rawgetp(L, LUA_REGISTRYINDEX, &kWithoutAssets) != LUA_TNIL;
                lua_pop(L, 1);
                const std::optional<Math::UUID> uuid = !withoutAssets ? IO::AssetIdFromText(text)
                                                       : text.empty() ? std::optional(Math::UUID::ZERO)
                                                                      : Math::UUID::FromString(text);
                if (!uuid)
                {
                    return false;
                }
                std::memcpy(field, uuid->GetBytes().data(), uuid->GetBytes().size());
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        void PushAsset(lua_State *L, const std::byte *field)
        {
            Math::UUID uuid;
            std::memcpy(static_cast<void *>(&uuid), field, sizeof(uuid));
            const std::string text = IO::AssetIdToText(uuid);
            lua_pushlstring(L, text.data(), text.size());
        }

        std::string WhyNot(const std::string &name, const FieldKind kind)
        {
            return kind == FieldKind::Asset
                       ? name + " cannot be that value: it takes the path of an asset that is there, a built-in mesh's name, or "
                                "\"\" for none (in a parallel system \"\" or a UUID)"
                       : name + " cannot be that value";
        }
    }

    void MarkWithoutAssets(lua_State *L)
    {
        lua_pushboolean(L, 1);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &kWithoutAssets);
    }

    const char *FieldLetters(const FieldKind kind)
    {
        switch (kind)
        {
        case FieldKind::Vector2:
            return "xy";
        case FieldKind::Vector3:
            return "xyz";
        case FieldKind::Vector4:
        case FieldKind::Quaternion:
            return "xyzw";
        case FieldKind::Color:
            return "rgba";
        default:
            return "";
        }
    }

    const ECS::FieldDesc *WholeField(const ECS::ComponentDesc &desc)
    {
        const bool whole =
            desc.fields.size() == 1 && desc.fields[0].name == "value" && *FieldLetters(desc.fields[0].kind) != '\0';
        return whole ? &desc.fields[0] : nullptr;
    }

    namespace
    {
        using Numbers = std::array<double, 4>;

        /// The numbers of an engine value (Vector3, Color, ...) of the kind
        bool FromEngineValue(lua_State *L, const int index, const FieldKind kind, Numbers &numbers)
        {
            const sol::stack_object value(L, index);
            if (kind == FieldKind::Vector2 && value.is<Math::Vector2>())
            {
                const auto &v = value.as<const Math::Vector2 &>();
                numbers = {v.x, v.y, 0.0, 0.0};
                return true;
            }
            if (kind == FieldKind::Vector3 && value.is<Math::Vector3>())
            {
                const auto &v = value.as<const Math::Vector3 &>();
                numbers = {v.x, v.y, v.z, 0.0};
                return true;
            }
            if (kind == FieldKind::Vector4 && value.is<Math::Vector4>())
            {
                const auto &v = value.as<const Math::Vector4 &>();
                numbers = {v.x, v.y, v.z, v.w};
                return true;
            }
            if (kind == FieldKind::Quaternion && value.is<Math::Quaternion>())
            {
                const auto &q = value.as<const Math::Quaternion &>();
                numbers = {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
                return true;
            }
            if (kind == FieldKind::Color && value.is<Common::Color>())
            {
                const auto &c = value.as<const Common::Color &>();
                numbers = {c.r, c.g, c.b, c.a};
                return true;
            }
            return false;
        }

        /// Numbers by letter or by position from the table at `index`. What it does not have keeps its value; false when it
        /// has anything else.
        bool FromTable(lua_State *L, const int index, const std::string_view letters, Numbers &numbers)
        {
            const int table = lua_absindex(L, index);
            for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1))
            {
                std::size_t at = letters.size();
                if (lua_type(L, -2) == LUA_TSTRING)
                {
                    std::size_t length = 0;
                    const char *key = lua_tolstring(L, -2, &length);
                    at = length == 1 ? std::min(letters.find(*key), letters.size()) : at;
                }
                else if (lua_isinteger(L, -2) != 0)
                {
                    const lua_Integer position = lua_tointeger(L, -2);
                    at = position >= 1 && static_cast<std::uint64_t>(position) <= letters.size()
                             ? static_cast<std::size_t>(position - 1)
                             : at;
                }
                if (at == letters.size() || lua_type(L, -1) != LUA_TNUMBER)
                {
                    lua_pop(L, 2);
                    return false;
                }
                numbers[at] = lua_tonumber(L, -1);
            }
            return true;
        }
    }

    bool ReadFieldValue(lua_State *L, const int index, const FieldKind kind, std::byte *field)
    {
        const int type = lua_type(L, index);
        Numbers numbers{};
        switch (kind)
        {
        case FieldKind::Bool:
            if (type != LUA_TBOOLEAN)
            {
                return false;
            }
            numbers[0] = lua_toboolean(L, index) != 0 ? 1.0 : 0.0;
            break;
        case FieldKind::Int:
        case FieldKind::Float:
            if (type != LUA_TNUMBER)
            {
                return false;
            }
            numbers[0] = lua_tonumber(L, index);
            break;
        case FieldKind::Entity:
        {
            if (lua_isinteger(L, index) == 0)
            {
                return false;
            }
            const ECS::Entity entity = EntityFromLua(lua_tointeger(L, index));
            std::memcpy(field, &entity, sizeof(entity));
            return true;
        }
        case FieldKind::Asset:
            return ReadAsset(L, index, field);
        default:
            ECS::LoadField(kind, field, numbers);
            if (type == LUA_TTABLE ? !FromTable(L, index, FieldLetters(kind), numbers)
                                   : !FromEngineValue(L, index, kind, numbers))
            {
                return false;
            }
            break;
        }
        return ECS::StoreField(kind, field, numbers);
    }

    namespace
    {
        /// ReadComponentValue's work. It may raise a Lua error (no memory), and no local of it needs its destructor then.
        std::optional<std::string> ReadValue(lua_State *L, const int index, const ECS::ComponentDesc &desc, std::byte *bytes)
        {
            const int type = lua_type(L, index);
            if (type == LUA_TNIL || type == LUA_TNONE || (type == LUA_TBOOLEAN && lua_toboolean(L, index) != 0))
            {
                return std::nullopt;
            }
            const int value = lua_absindex(L, index);
            const ECS::FieldDesc *const whole = WholeField(desc);
            if (whole != nullptr)
            {
                // {value = ...} as well as {x = ...} and Vector3(...)
                bool named = false;
                if (type == LUA_TTABLE)
                {
                    lua_pushliteral(L, "value");
                    named = lua_rawget(L, value) != LUA_TNIL;
                    lua_pop(L, 1);
                }
                if (!named)
                {
                    return ReadFieldValue(L, value, whole->kind, bytes + whole->offset)
                               ? std::nullopt
                               : std::optional(std::format("{} cannot be that value: it takes {}", desc.name,
                                                           *FieldLetters(whole->kind) == 'r' ? "a Color or numbers r, g, b, a"
                                                                                             : "a vector or numbers by letter"));
                }
            }
            if (type != LUA_TTABLE)
            {
                return std::format("{} takes a table of fields, not a {}", desc.name, lua_typename(L, type));
            }
            for (lua_pushnil(L); lua_next(L, value) != 0; lua_pop(L, 1))
            {
                std::string_view name;
                if (lua_type(L, -2) == LUA_TSTRING)
                {
                    std::size_t length = 0;
                    const char *key = lua_tolstring(L, -2, &length);
                    name = {key, length};
                }
                const auto field = std::ranges::find(desc.fields, name, &ECS::FieldDesc::name);
                if (field == desc.fields.end() || !ReadFieldValue(L, -1, field->kind, bytes + field->offset))
                {
                    std::string error = field == desc.fields.end() ? std::format("{} has no field '{}'", desc.name, name)
                                                                   : WhyNot(std::format("{}.{}", desc.name, name), field->kind);
                    lua_pop(L, 2);
                    return error;
                }
            }
            return std::nullopt;
        }

        struct Reading
        {
            const ECS::ComponentDesc &desc;
            std::byte *bytes;
            std::optional<std::string> error{};
        };

        int ReadProtected(lua_State *L)
        {
            auto &reading = *static_cast<Reading *>(lua_touserdata(L, 1));
            reading.error = ReadValue(L, 2, reading.desc, reading.bytes);
            return 0;
        }
    }

    std::optional<std::string> ReadComponentValue(lua_State *L, const int index, const ECS::ComponentDesc &desc,
                                                  std::byte *bytes)
    {
        // The callers hold vectors and strings, which an error that jumps past them would leak
        const int value = lua_type(L, index) == LUA_TNONE ? 0 : lua_absindex(L, index);
        if (lua_checkstack(L, 4) == 0)
        {
            return "not enough memory";
        }
        Reading reading{.desc = desc, .bytes = bytes};
        lua_pushcfunction(L, &ReadProtected);
        lua_pushlightuserdata(L, &reading);
        if (value != 0)
        {
            lua_pushvalue(L, value);
        }
        if (lua_pcall(L, value != 0 ? 2 : 1, 0, 0) != LUA_OK)
        {
            reading.error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "Lua error";
            lua_pop(L, 1);
        }
        return std::move(reading.error);
    }

    namespace
    {
        void PushFieldValue(lua_State *L, const FieldKind kind, const std::byte *field)
        {
            if (kind == FieldKind::Entity)
            {
                ECS::Entity entity;
                std::memcpy(&entity, field, sizeof(entity));
                lua_pushinteger(L, EntityToLua(entity));
                return;
            }
            if (kind == FieldKind::Asset)
            {
                PushAsset(L, field);
                return;
            }
            Numbers n{};
            ECS::LoadField(kind, field, n);
            const auto f = [&n](const std::size_t i) { return static_cast<float>(n[i]); };
            switch (kind)
            {
            case FieldKind::Bool:
                lua_pushboolean(L, n[0] != 0.0 ? 1 : 0);
                break;
            case FieldKind::Int:
                lua_pushinteger(L, static_cast<lua_Integer>(n[0]));
                break;
            case FieldKind::Vector2:
                sol::stack::push(L, Math::Vector2(f(0), f(1)));
                break;
            case FieldKind::Vector3:
                sol::stack::push(L, Math::Vector3(f(0), f(1), f(2)));
                break;
            case FieldKind::Vector4:
                sol::stack::push(L, Math::Vector4(f(0), f(1), f(2), f(3)));
                break;
            case FieldKind::Quaternion:
                sol::stack::push(L, Math::Quaternion(f(3), f(0), f(1), f(2)));
                break;
            case FieldKind::Color:
                sol::stack::push(L, Common::Color(f(0), f(1), f(2), f(3)));
                break;
            default:
                lua_pushnumber(L, n[0]);
                break;
            }
        }
    }

    void PushComponentValue(lua_State *L, const ECS::ComponentDesc &desc, const std::byte *bytes)
    {
        if (const ECS::FieldDesc *const whole = WholeField(desc))
        {
            PushFieldValue(L, whole->kind, bytes + whole->offset);
            return;
        }
        lua_createtable(L, 0, static_cast<int>(desc.fields.size()));
        for (const ECS::FieldDesc &field : desc.fields)
        {
            PushFieldValue(L, field.kind, bytes + field.offset);
            lua_setfield(L, -2, field.name.c_str());
        }
    }
}

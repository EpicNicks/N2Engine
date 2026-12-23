#include "LuaChunkView.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "LuaEntityValues.hpp"

// A Lua error here can unwind with longjmp, so a function that can raise one has nothing in it to destroy or to catch. That
// also goes for what is inlined into it: MSVC takes a call into C for one that never unwinds, and in an optimized build the
// longjmp out of it then destroyed temporaries that were gone already.
#ifdef _MSC_VER
#define N2_LUA_NOINLINE __declspec(noinline)
#else
#define N2_LUA_NOINLINE __attribute__((noinline))
#endif

namespace N2Engine::Scripting
{
    using ECS::ComponentId;
    using ECS::FieldKind;
    using ECS::FieldLetters;
    using ECS::WholeField;

    namespace
    {
        /// As a float, past whose range is an infinity (a plain conversion would be undefined)
        float Narrow(const double value)
        {
            constexpr double largest = std::numeric_limits<float>::max();
            return value > largest    ? std::numeric_limits<float>::infinity()
                   : value < -largest ? -std::numeric_limits<float>::infinity()
                                      : static_cast<float>(value);
        }

        void PushElement(lua_State *L, const FieldKind kind, const std::byte *at)
        {
            switch (kind)
            {
            case FieldKind::Bool:
                lua_pushboolean(L, *at != std::byte{0} ? 1 : 0);
                break;
            case FieldKind::Int:
            {
                std::int32_t value;
                std::memcpy(&value, at, sizeof(value));
                lua_pushinteger(L, value);
                break;
            }
            case FieldKind::Entity:
            {
                ECS::Entity value;
                std::memcpy(&value, at, sizeof(value));
                lua_pushinteger(L, EntityToLua(value));
                break;
            }
            default:
            {
                float value;
                std::memcpy(&value, at, sizeof(value));
                lua_pushnumber(L, static_cast<lua_Number>(value));
                break;
            }
            }
        }

        /// The value on top of the stack, or false when it does not fit
        bool StoreElement(lua_State *L, const FieldKind kind, std::byte *at)
        {
            switch (kind)
            {
            case FieldKind::Bool:
                if (lua_type(L, -1) != LUA_TBOOLEAN)
                {
                    return false;
                }
                *at = lua_toboolean(L, -1) != 0 ? std::byte{1} : std::byte{0};
                return true;
            case FieldKind::Int:
            {
                int whole = 0;
                const lua_Integer value = lua_type(L, -1) == LUA_TNUMBER ? lua_tointegerx(L, -1, &whole) : 0;
                if (whole == 0 || value < std::numeric_limits<std::int32_t>::min() ||
                    value > std::numeric_limits<std::int32_t>::max())
                {
                    return false;
                }
                const auto narrow = static_cast<std::int32_t>(value);
                std::memcpy(at, &narrow, sizeof(narrow));
                return true;
            }
            case FieldKind::Entity:
            {
                if (lua_isinteger(L, -1) == 0)
                {
                    return false;
                }
                const ECS::Entity value = EntityFromLua(lua_tointeger(L, -1));
                std::memcpy(at, &value, sizeof(value));
                return true;
            }
            default:
            {
                if (lua_type(L, -1) != LUA_TNUMBER)
                {
                    return false;
                }
                const float value = Narrow(lua_tonumber(L, -1));
                std::memcpy(at, &value, sizeof(value));
                return true;
            }
            }
        }
    }

    bool LuaChunkView::Make(lua_State *L, const std::vector<Component> &components, std::string &error)
    {
        Release();
        _components = components;
        _strides.clear();
        _nodes = {{.name = "chunk"}};
        _arrays.clear();
        _assets.clear();
        _arrays.push_back({.node = 0, .key = "entities", .label = "entities", .column = kHandles, .kind = FieldKind::Entity});
        for (std::uint32_t i = 0; i < _components.size(); ++i)
        {
            const Component &component = _components[i];
            const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(component.type);
            _strides.push_back(desc.size);
            const auto top = static_cast<std::uint32_t>(_nodes.size());
            _nodes.push_back({.name = component.name, .key = component.name});
            const ECS::FieldDesc *const whole = WholeField(desc);
            for (const ECS::FieldDesc &field : desc.fields)
            {
                if (field.kind == FieldKind::Asset)
                {
                    _assets.emplace_back(top, field.name);
                    continue;
                }
                const std::string_view letters = FieldLetters(field.kind);
                if (letters.empty())
                {
                    _arrays.push_back({.node = top,
                                       .key = field.name,
                                       .label = component.name + '.' + field.name,
                                       .column = i,
                                       .offset = field.offset,
                                       .kind = field.kind,
                                       .write = component.write});
                    continue;
                }
                std::uint32_t node = top;
                if (&field != whole)
                {
                    node = static_cast<std::uint32_t>(_nodes.size());
                    _nodes.push_back({.name = component.name + '.' + field.name, .key = field.name, .parent = top});
                }
                for (std::size_t letter = 0; letter < letters.size(); ++letter)
                {
                    _arrays.push_back({.node = node,
                                       .key = std::string(1, letters[letter]),
                                       .label = _nodes[node].name + '.' + letters[letter],
                                       .column = i,
                                       .offset = field.offset + letter * sizeof(float),
                                       .kind = FieldKind::Float,
                                       .write = component.write});
                }
            }
        }

        _L = L;
        lua_pushcfunction(L, &MakeTables);
        lua_pushlightuserdata(L, this);
        if (lua_pcall(L, 1, 0, 0) != LUA_OK)
        {
            error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "Lua error";
            lua_pop(L, 1);
            Release();
            return false;
        }
        return true;
    }

    void LuaChunkView::Release()
    {
        if (_L != nullptr && _tables != LUA_NOREF)
        {
            luaL_unref(_L, LUA_REGISTRYINDEX, _tables);
        }
        _tables = LUA_NOREF;
        _L = nullptr;
    }

    LuaChunkView &LuaChunkView::Self(lua_State *L)
    {
        return *static_cast<LuaChunkView *>(lua_touserdata(L, lua_upvalueindex(1)));
    }

    int LuaChunkView::MakeTables(lua_State *L)
    {
        auto &self = *static_cast<LuaChunkView *>(lua_touserdata(L, 1));
        lua_createtable(L, static_cast<int>(self._nodes.size() + self._arrays.size()), 0);
        const int tables = lua_gettop(L);
        for (std::size_t node = 0; node < self._nodes.size(); ++node)
        {
            lua_newtable(L);
            lua_createtable(L, 0, 3); // its metatable
            for (const auto &[name, function] : {std::pair{"__index", &Index}, std::pair{"__newindex", &NewIndex}})
            {
                lua_pushlightuserdata(L, &self);
                lua_pushinteger(L, static_cast<lua_Integer>(node));
                lua_pushcclosure(L, function, 2);
                lua_setfield(L, -2, name);
            }
            lua_pushliteral(L, "protected");
            lua_setfield(L, -2, "__metatable");
            lua_setmetatable(L, -2);
            lua_rawseti(L, tables, static_cast<lua_Integer>(node + 1));
        }
        for (std::size_t array = 0; array < self._arrays.size(); ++array)
        {
            lua_newtable(L);
            lua_rawseti(L, tables, static_cast<lua_Integer>(self._nodes.size() + array + 1));
        }

        // The tables of components go into the chunk's, and those of fields with letters into their component's
        for (std::size_t node = 1; node < self._nodes.size(); ++node)
        {
            lua_rawgeti(L, tables, static_cast<lua_Integer>(self._nodes[node].parent + 1));
            lua_pushstring(L, self._nodes[node].key.c_str());
            lua_rawgeti(L, tables, static_cast<lua_Integer>(node + 1));
            lua_rawset(L, -3);
            lua_pop(L, 1);
        }

        lua_rawgeti(L, tables, 1);
        for (const auto &[name, function] : {std::pair{"Create", &Create}, std::pair{"Destroy", &Destroy},
                                             std::pair{"Set", &Set}, std::pair{"Remove", &Remove}})
        {
            lua_pushstring(L, name);
            lua_pushlightuserdata(L, &self);
            lua_pushcclosure(L, function, 1);
            lua_rawset(L, -3);
        }
        lua_pop(L, 1);
        self._tables = luaL_ref(L, LUA_REGISTRYINDEX);
        return 0;
    }

    const std::byte *LuaChunkView::At(const Array &array) const
    {
        return array.column == kHandles ? reinterpret_cast<const std::byte *>(_chunk->Handles().data())
                                        : _columns[array.column] + array.offset;
    }

    void LuaChunkView::PushTable(lua_State *L, const std::size_t index) const
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, _tables);
        lua_rawgeti(L, -1, static_cast<lua_Integer>(index + 1));
        lua_remove(L, -2);
    }

    LuaChunkView::Array *LuaChunkView::Find(const std::uint32_t node, const char *key)
    {
        for (Array &array : _arrays)
        {
            if (array.node == node && array.key == key)
            {
                return &array;
            }
        }
        return nullptr;
    }

    /// Leaves its table, filled, on the stack
    void LuaChunkView::Fill(lua_State *L, Array &array)
    {
        PushTable(L, _nodes.size() + static_cast<std::size_t>(&array - _arrays.data()));
        const int count = static_cast<int>(_chunk->Count());
        const std::size_t stride = array.column == kHandles ? sizeof(ECS::Entity) : _strides[array.column];
        const std::byte *at = At(array);
        const int before = array.filled;
        array.filled = std::max(before, count); // should an allocation fail part way
        for (int i = 1; i <= count; ++i, at += stride)
        {
            PushElement(L, array.kind, at);
            lua_rawseti(L, -2, i);
        }
        // What a longer chunk left, so that # and ipairs are right
        for (int i = count + 1; i <= before; ++i)
        {
            lua_pushnil(L);
            lua_rawseti(L, -2, i);
        }
        array.filled = count;
    }

    void LuaChunkView::WriteBack(const Array &array)
    {
        PushTable(_L, array.node);
        lua_pushstring(_L, array.key.c_str());
        lua_rawget(_L, -2); // the system may have put a table of its own there
        if (lua_type(_L, -1) != LUA_TTABLE)
        {
            luaL_error(_L, "chunk.%s is not a table any more", array.label.c_str());
        }
        const int count = static_cast<int>(_chunk->Count());
        const std::size_t stride = _strides[array.column];
        // The arrays of a component that the system writes are writable
        auto *at = const_cast<std::byte *>(At(array));
        for (int i = 1; i <= count; ++i, at += stride)
        {
            lua_rawgeti(_L, -1, i);
            if (!StoreElement(_L, array.kind, at))
            {
                luaL_error(_L, "chunk.%s[%d] cannot be a %s of that value", array.label.c_str(), i, luaL_typename(_L, -1));
            }
            lua_pop(_L, 1);
        }
        lua_pop(_L, 2);
    }

    void LuaChunkView::CheckUnchanged(const Array &array)
    {
        PushTable(_L, _nodes.size() + static_cast<std::size_t>(&array - _arrays.data()));
        const int count = static_cast<int>(_chunk->Count());
        const std::size_t stride = array.column == kHandles ? sizeof(ECS::Entity) : _strides[array.column];
        const std::byte *at = At(array);
        for (int i = 1; i <= count; ++i, at += stride)
        {
            PushElement(_L, array.kind, at);
            lua_rawgeti(_L, -2, i);
            const bool bothNan = lua_type(_L, -1) == LUA_TNUMBER && lua_type(_L, -2) == LUA_TNUMBER &&
                                 std::isnan(lua_tonumber(_L, -1)) && std::isnan(lua_tonumber(_L, -2));
            if (lua_rawequal(_L, -1, -2) == 0 && !bothNan)
            {
                luaL_error(_L, "it changed chunk.%s, which it only reads: name the component in 'writes'",
                           array.label.c_str());
            }
            lua_pop(_L, 2);
        }
        lua_pop(_L, 1);
    }

    int LuaChunkView::Index(lua_State *L)
    {
        LuaChunkView &self = Self(L);
        const auto node = static_cast<std::uint32_t>(lua_tointeger(L, lua_upvalueindex(2)));
        const char *const key = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : "?";
        Array *const array = self.Find(node, key);
        if (array == nullptr)
        {
            if (std::ranges::any_of(self._assets, [&](const auto &asset) { return asset.first == node && asset.second == key; }))
            {
                return luaL_error(L, "%s.%s is an asset, and those have no array: use Entities.Get, or chunk:Set to change it",
                                  self._nodes[node].name.c_str(), key);
            }
            return node == 0 ? luaL_error(L, "the chunk has no '%s': name the component in 'reads' or 'writes'", key)
                             : luaL_error(L, "%s has no field '%s'", self._nodes[node].name.c_str(), key);
        }
        if (self._chunk == nullptr)
        {
            return luaL_error(L, "a chunk can only be used while its system runs");
        }
        self.Fill(L, *array);
        lua_pushvalue(L, 2);
        lua_pushvalue(L, -2);
        lua_rawset(L, 1);
        array->touched = true;
        return 1;
    }

    int LuaChunkView::NewIndex(lua_State *L)
    {
        LuaChunkView &self = Self(L);
        const auto node = static_cast<std::uint32_t>(lua_tointeger(L, lua_upvalueindex(2)));
        const char *const key = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : "?";
        Array *const array = self.Find(node, key);
        if (array == nullptr || !array->write || lua_type(L, 3) != LUA_TTABLE || self._chunk == nullptr)
        {
            return luaL_error(L, "%s.%s cannot be set", self._nodes[node].name.c_str(), key);
        }
        // A whole array of the system's own
        lua_rawset(L, 1);
        array->touched = true;
        return 0;
    }

    int LuaChunkView::Body(lua_State *L)
    {
        auto &self = *static_cast<LuaChunkView *>(lua_touserdata(L, 1));
        const auto dt = static_cast<lua_Number>(self._chunk->DeltaTime());
        self.PushTable(L, 0);
        lua_pushliteral(L, "count");
        lua_pushinteger(L, static_cast<lua_Integer>(self._chunk->Count()));
        lua_rawset(L, -3);
        lua_pushvalue(L, 2);
        lua_insert(L, -2);
        lua_pushnumber(L, dt);
        lua_call(L, 2, 0);
        for (const Array &array : self._arrays)
        {
            if (array.touched && !array.write && self._chunk->Index() == 0)
            {
                self.CheckUnchanged(array); // the first chunk of a run is enough to tell its author
            }
        }
        for (const Array &array : self._arrays)
        {
            if (array.touched && array.write)
            {
                self.WriteBack(array);
            }
        }
        return 0;
    }

    bool LuaChunkView::Run(const ECS::ChunkView &chunk, int &status)
    {
        _chunk = &chunk;
        _columns.clear();
        for (const Component &component : _components)
        {
            _columns.push_back(static_cast<const std::byte *>(chunk.Find(component.type)));
        }
        lua_pushcfunction(_L, &Body);
        lua_insert(_L, -2);
        lua_pushlightuserdata(_L, this);
        lua_insert(_L, -2);
        status = lua_pcall(_L, 2, 0, 0);
        _chunk = nullptr;
        // The next chunk fills its own. Setting a key that is there to nil allocates nothing, and its string is alive.
        for (Array &array : _arrays)
        {
            if (array.touched)
            {
                array.touched = false;
                PushTable(_L, array.node);
                lua_pushstring(_L, array.key.c_str());
                lua_pushnil(_L);
                lua_rawset(_L, -3);
                lua_pop(_L, 1);
            }
        }
        return status == LUA_OK;
    }

    // ---------------------------------------------------------------- commands

    template <typename Work>
    N2_LUA_NOINLINE bool LuaChunkView::Try(const Work &work)
    {
        _error.clear();
        try
        {
            _error = work(_chunk->Commands()).value_or("");
        }
        catch (const std::exception &e)
        {
            _error = e.what();
        }
        return _error.empty();
    }

    template <typename Work>
    int LuaChunkView::Command(lua_State *L, const char *name, const Work &work)
    {
        LuaChunkView &self = Self(L);
        if (lua_type(L, 1) != LUA_TTABLE)
        {
            return luaL_error(L, "call it with a colon: chunk:%s(...)", name);
        }
        if (self._chunk == nullptr)
        {
            return luaL_error(L, "a chunk can only be used while its system runs");
        }
        return self.Try(work) ? 0 : luaL_error(L, "chunk:%s: %s", name, self._error.c_str());
    }

    namespace
    {
        /// The type a Lua argument names, or the error
        std::optional<std::string> TypeOf(lua_State *L, const int index, ComponentId &type)
        {
            const char *const name = lua_type(L, index) == LUA_TSTRING ? lua_tostring(L, index) : "";
            type = ECS::ComponentTypes::Find(name);
            return type.IsValid() ? std::nullopt : std::optional(std::format("there is no entity component '{}'", name));
        }

        std::optional<std::string> EntityAt(lua_State *L, const int index, ECS::Entity &entity)
        {
            if (lua_isinteger(L, index) == 0)
            {
                return std::format("expected an entity (an integer of chunk.entities), not a {}", luaL_typename(L, index));
            }
            entity = EntityFromLua(lua_tointeger(L, index));
            return std::nullopt;
        }
    }

    std::optional<std::string> ReadEntityTemplate(lua_State *L, const int index, ECS::EntityTemplate &with)
    {
        if (lua_type(L, index) != LUA_TTABLE)
        {
            return "expected a table of components by name, such as { Position = {x = 1} }";
        }
        const int table = lua_absindex(L, index);
        for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1))
        {
            ComponentId type;
            std::optional<std::string> error = TypeOf(L, -2, type);
            if (!error)
            {
                const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(type);
                const auto there = with.Values().find(type);
                std::vector<std::byte> bytes = there != with.Values().end() ? there->second : desc.defaults;
                error = ReadComponentValue(L, -1, desc, bytes.data());
                with.With(type, bytes);
            }
            if (error)
            {
                lua_pop(L, 2);
                return error;
            }
        }
        return std::nullopt;
    }

    int LuaChunkView::Create(lua_State *L)
    {
        return Command(L, "Create", [L](ECS::EntityCommands &commands) -> std::optional<std::string>
        {
            const bool counted = lua_type(L, 3) > LUA_TNIL;
            const lua_Integer count = counted ? (lua_isinteger(L, 3) != 0 ? lua_tointeger(L, 3) : -1) : 1;
            if (count < 0 || count > 1'000'000)
            {
                return "the count must be a whole number from 0 to 1000000";
            }
            ECS::EntityTemplate with;
            if (auto error = ReadEntityTemplate(L, 2, with))
            {
                return error;
            }
            commands.Create(with, static_cast<std::size_t>(count));
            return std::nullopt;
        });
    }

    int LuaChunkView::Destroy(lua_State *L)
    {
        return Command(L, "Destroy", [L](ECS::EntityCommands &commands) -> std::optional<std::string>
        {
            ECS::Entity entity;
            if (auto error = EntityAt(L, 2, entity))
            {
                return error;
            }
            commands.Destroy(entity);
            return std::nullopt;
        });
    }

    int LuaChunkView::Set(lua_State *L)
    {
        return Command(L, "Set", [L](ECS::EntityCommands &commands) -> std::optional<std::string>
        {
            ECS::Entity entity;
            ComponentId type;
            if (auto error = EntityAt(L, 2, entity))
            {
                return error;
            }
            if (auto error = TypeOf(L, 3, type))
            {
                return error;
            }
            const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(type);
            std::vector<std::byte> bytes = desc.defaults;
            if (auto error = ReadComponentValue(L, 4, desc, bytes.data()))
            {
                return error;
            }
            commands.Set(entity, type, bytes);
            return std::nullopt;
        });
    }

    int LuaChunkView::Remove(lua_State *L)
    {
        return Command(L, "Remove", [L](ECS::EntityCommands &commands) -> std::optional<std::string>
        {
            ECS::Entity entity;
            ComponentId type;
            if (auto error = EntityAt(L, 2, entity))
            {
                return error;
            }
            if (auto error = TypeOf(L, 3, type))
            {
                return error;
            }
            commands.Remove(entity, type);
            return std::nullopt;
        });
    }
}

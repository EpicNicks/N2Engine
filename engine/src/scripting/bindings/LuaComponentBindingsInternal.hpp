#pragma once

// Shared by the translation units of the component bindings (Lua*ComponentBindings.cpp, LuaMaterialBindings.cpp). The
// component types are bound a family per file, because one file of all of them needed about 3.6 GB to compile with GCC 14.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/base/Asset.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"
#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Scripting::Bindings
{
    // BindComponents calls these, in this order, after it has bound Component
    /// The built-in shapes, Sprite2D, MeshRenderer, TextRenderer and Light
    void BindRendererComponents(LuaRuntime &runtime);
    /// ParticleSystem and SoftBody
    void BindEffectComponents(LuaRuntime &runtime);
    /// LuaComponent, ScriptCoroutine and WaitForSecondsRealtime
    void BindScriptComponents(LuaRuntime &runtime);
    /// MaterialInstance, the Material table and the Model table
    void BindMaterialAndModel(LuaRuntime &runtime);
    /// PluginComponent, the reference to a native plugin's component (LuaPluginComponentBindings.cpp)
    void BindPluginComponents(LuaRuntime &runtime);

    /// A loaded plugin's component as a PluginComponent reference; nil for any other component, a missing one included
    sol::object PluginComponentToLua(Component &component, lua_State *state);
    /// The reference's validity and identity when `object` is a PluginComponent reference
    std::optional<ComponentRefBase> PluginComponentRefOf(const sol::object &object);
    /// GetComponent and GetComponents for a "<plugin>.<component>" name: only components of a loaded plugin's type
    sol::object GetPluginComponent(const GameObject &gameObject, const std::string &typeName, sol::this_state state);
    sol::object GetPluginComponents(const GameObject &gameObject, const std::string &typeName, sol::this_state state);

    /// A slot's material as an instance handle, or nil for an empty slot; `adopt` puts the handle's clone into the slot on
    /// its first write (empty: writes go straight to the material)
    sol::object MaterialInstanceFor(sol::this_state state, std::shared_ptr<Rendering::Material> material,
                                    std::function<void(std::shared_ptr<Rendering::Material>)> adopt);
    /// The material's path as scripts see it, or nil for null
    sol::optional<std::string> MaterialPathOrNil(const std::shared_ptr<Rendering::Material> &material);
    /// A material slot's index from Lua (1-based) as a 0-based index; raises a Lua error below 1
    inline std::size_t MaterialSlot(const std::int64_t index, const std::string_view caller)
    {
        if (index < 1)
        {
            throw std::runtime_error(std::format("{}: material slots count from 1, got {}", caller, index));
        }
        return static_cast<std::size_t>(index - 1);
    }
    /// What scripts see as an asset's path: its res:// (or user://) path for a project asset, else `fallback`
    std::string AssetPathForLua(const Base::Asset &asset, const std::string &fallback);

    /// An enum value from its name (the names the scene file and the inspector use); an unknown name is an error
    /// naming `caller` and the options
    template <typename E>
    E ParseEnumName(const std::string &name, const std::string_view caller)
    {
        const std::vector<std::string> options = FieldTraits<E>::EnumOptions();
        const auto it = std::ranges::find(options, name);
        if (it == options.end())
        {
            std::string expected;
            for (const std::string &option : options)
            {
                expected += expected.empty() ? option : ", " + option;
            }
            throw std::runtime_error(std::format("{}: unknown value '{}'. Expected one of: {}", caller, name, expected));
        }
        return static_cast<E>(std::distance(options.begin(), it));
    }

    template <typename E>
    std::string EnumName(const E value)
    {
        return nlohmann::json(value).template get<std::string>();
    }
}

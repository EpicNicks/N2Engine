#pragma once

// Shared by the translation units of the component bindings (Lua*ComponentBindings.cpp, LuaMaterialBindings.cpp). The
// component types are bound a family per file, because one file of all of them needed about 3.6 GB to compile with GCC 14.

#include <algorithm>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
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

    /// A slot's material as an instance handle, or nil for an empty slot; `adopt` puts the handle's clone into the slot on
    /// its first write (empty: writes go straight to the material)
    sol::object MaterialInstanceFor(sol::this_state state, std::shared_ptr<Rendering::Material> material,
                                    std::function<void(std::shared_ptr<Rendering::Material>)> adopt);
    /// The material's path as scripts see it, or nil for null
    sol::optional<std::string> MaterialPathOrNil(const std::shared_ptr<Rendering::Material> &material);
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

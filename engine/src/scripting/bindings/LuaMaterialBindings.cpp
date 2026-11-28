#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/common/Color.hpp"
#include "engine/io/Resources.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Model.hpp"
#include "engine/rendering/Shader.hpp"
#include "engine/rendering/Texture.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        /// A Lua material handle (the `MaterialInstance` type). Material.Load gives one on the SHARED asset (a write changes every user of
        /// the .mat, as Unity's sharedMaterial does); renderer:GetMaterialInstance gives one that is copy-on-write per renderer slot: its
        /// first write clones the asset's Material, puts the clone in the slot, and writes there, so one object's change never recolours
        /// the others. Runtime only: nothing here is serialized, replicated, snapshotted for rollback or hashed (rendering is not
        /// simulation state; the Material's values live on the render side and no state hash reads them)
        struct LuaMaterialHandle
        {
            std::shared_ptr<Rendering::Material> material;
            /// Puts a clone into the slot this handle came from (empty for a handle on the shared asset)
            std::function<void(std::shared_ptr<Rendering::Material>)> adopt;
            bool owned = false;

            /// The material a write goes to: the clone, made on the first write of an instance
            Rendering::Material &ForWrite()
            {
                if (adopt && !owned)
                {
                    material = material->Clone();
                    adopt(material);
                    owned = true;
                }
                return *material;
            }
        };
    }

    sol::optional<std::string> MaterialPathOrNil(const std::shared_ptr<Rendering::Material> &material)
    {
        if (!material)
        {
            return sol::nullopt;
        }
        return AssetPathForLua(*material, material->GetSourcePath());
    }

    /// A slot's material as an instance handle, or nil for an empty slot
    sol::object MaterialInstanceFor(sol::this_state state, std::shared_ptr<Rendering::Material> material,
                                    std::function<void(std::shared_ptr<Rendering::Material>)> adopt)
    {
        if (!material)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        return sol::make_object(state, LuaMaterialHandle{std::move(material), std::move(adopt), false});
    }

    sol::object PrivateMaterialInstance(const sol::this_state state, std::shared_ptr<Rendering::Material> material)
    {
        return MaterialInstanceFor(state, std::move(material), {});
    }

    void BindMaterialAndModel(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();

        // ===== Material (global) and MaterialInstance: a .mat's values at runtime (user shaders, stage 5b) =====
        // Setters return true, or false with one warning when the name is not a parameter of the material's shader or the setter does not fit
        // its type (the same rule as the C++ Material). SetTexture takes a texture path (nil clears it) and raises an error if it does not load.
        lua.new_usertype<LuaMaterialHandle>("MaterialInstance", sol::no_constructor,
            "SetFloat", [](LuaMaterialHandle &h, const std::string &name, const double v)
            { return h.ForWrite().SetFloat(name, static_cast<float>(v)); },
            "SetInt", [](LuaMaterialHandle &h, const std::string &name, const std::int64_t v)
            { return h.ForWrite().SetInt(name, static_cast<int>(v)); },
            "SetVec2", [](LuaMaterialHandle &h, const std::string &name, const double x, const double y)
            { return h.ForWrite().SetVec2(name, static_cast<float>(x), static_cast<float>(y)); },
            "SetVec3", [](LuaMaterialHandle &h, const std::string &name, const double x, const double y, const double z)
            { return h.ForWrite().SetVec3(name, static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)); },
            "SetVec4", [](LuaMaterialHandle &h, const std::string &name, const double x, const double y, const double z, const double w)
            { return h.ForWrite().SetVec4(name, static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), static_cast<float>(w)); },
            "SetColor", [](LuaMaterialHandle &h, const std::string &name, const Common::Color &color)
            { return h.ForWrite().SetColor(name, color); },
            // A mat3 (nine numbers) or mat4 (sixteen), row by row: Lua's table or a list of numbers. Anything else is an error
            "SetMat3", [](LuaMaterialHandle &h, const std::string &name, const sol::table &rows)
            {
                std::array<float, 9> values{};
                if (rows.size() != 9)
                {
                    throw std::runtime_error("MaterialInstance:SetMat3 needs a table of 9 numbers, row by row");
                }
                for (std::size_t i = 0; i < 9; ++i)
                {
                    values[i] = rows.get<sol::optional<float>>(i + 1).value_or(0.0f);
                }
                return h.ForWrite().SetMat3(name, values);
            },
            "SetMat4", [](LuaMaterialHandle &h, const std::string &name, const sol::table &rows)
            {
                std::array<float, 16> values{};
                if (rows.size() != 16)
                {
                    throw std::runtime_error("MaterialInstance:SetMat4 needs a table of 16 numbers, row by row");
                }
                for (std::size_t i = 0; i < 16; ++i)
                {
                    values[i] = rows.get<sol::optional<float>>(i + 1).value_or(0.0f);
                }
                return h.ForWrite().SetMat4(name, values);
            },
            "SetTexture", [](LuaMaterialHandle &h, const std::string &name, sol::optional<std::string> path)
            {
                std::shared_ptr<Rendering::Texture> texture;
                if (path)
                {
                    texture = IO::Resources::Instance().Load<Rendering::Texture>(std::filesystem::path(*path));
                    if (!texture || !texture->IsLoaded())
                    {
                        throw std::runtime_error(std::format("MaterialInstance:SetTexture: can't load texture '{}'", *path));
                    }
                }
                return h.ForWrite().SetTexture(name, std::move(texture));
            },
            "GetFloat", [](const LuaMaterialHandle &h, const std::string &name) -> sol::optional<double>
            {
                const auto param = h.material->GetParam(name);
                const auto *declared = h.material->GetShader() ? h.material->GetShader()->FindParam(name) : nullptr;
                if (!param || !declared || Rendering::IsTextureParam(declared->type))
                {
                    return sol::nullopt;
                }
                return static_cast<double>(param->value[0]);
            },
            "GetPath", [](const LuaMaterialHandle &h) { return MaterialPathOrNil(h.material); });
        lua["Material"] = lua.create_table_with(
            "Load", [](const std::string &path, sol::this_state state)
            {
                return sol::make_object(state, LuaMaterialHandle{LoadMaterialOrThrow(path, "Material.Load"), {}, false});
            }
        );

        // ===== Model (global): a model file's GameObject hierarchy =====
        // Model.Instantiate(path [, parent]): the root object of a new instance. Under `parent` when given (at its
        // origin); otherwise in no scene yet, owned by the script until a scene or parent holds it (as
        // GameObject.Create's are). A model that doesn't load raises an error.
        const auto instantiate = [](const std::string &path, GameObjectRef *parent) -> GameObjectRef
        {
            const auto model = IO::Resources::Instance().Load<Rendering::Model>(std::filesystem::path(path));
            if (!model || !model->IsLoaded())
            {
                throw std::runtime_error(std::format("Model.Instantiate: can't load model '{}'", path));
            }
            GameObject::Ptr root = model->Instantiate();
            if (!root)
            {
                throw std::runtime_error(std::format("Model.Instantiate: can't instantiate '{}'", path));
            }
            if (parent)
            {
                const GameObject::Ptr parentObject = parent->Pin();
                parentObject->AddChild(root, false);
                if (root->GetParent() == parentObject)
                {
                    return GameObjectRef(root); // the parent owns it
                }
            }
            return GameObjectRef::Owning(std::move(root));
        };
        lua["Model"] = lua.create_table_with(
            "Instantiate", sol::overload(
                [instantiate](const std::string &path) { return instantiate(path, nullptr); },
                [instantiate](const std::string &path, GameObjectRef *parent) { return instantiate(path, parent); }
            )
        );
    }
}

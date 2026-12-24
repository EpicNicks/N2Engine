// The Lua side of entities (docs/entities.html#crowd): the Crowd component and the Entities table. Systems
// are in LuaSystems.cpp.

#include "engine/scripting/bindings/LuaBindings.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <format>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <math/Vector2.hpp>
#include <math/Vector3.hpp>

#include "../LuaEntityValues.hpp"
#include "LuaComponentBindingsInternal.hpp"
#include "LuaEnumNames.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/common/Color.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityPrefab.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/ecs/EntityTypes.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaPrefab.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/LuaSystems.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        [[noreturn]] void Raise(const std::string_view caller, const std::string &message)
        {
            throw std::runtime_error(std::format("{}: {}", caller, message));
        }

        /// The type of that name, with those that the project's Lua systems describe
        ECS::ComponentId TypeNamed(const std::string &name, const std::string_view caller)
        {
            ECS::RegisterBuiltInTypes();
            ECS::ComponentId type = ECS::ComponentTypes::Find(name);
            if (!type.IsValid())
            {
                LuaSystems::Instance().Load();
                type = ECS::ComponentTypes::Find(name);
            }
            if (!type.IsValid())
            {
                Raise(caller, std::format("there is no entity component '{}'", name));
            }
            return type;
        }

        /// The current scene's entities, made when there are none yet
        ECS::Entities &Store(const std::string_view caller)
        {
            Scene *const scene = SceneManager::GetCurScene();
            if (scene == nullptr)
            {
                Raise(caller, "no scene is loaded");
            }
            return scene->GetOrCreateEntities();
        }

        /// The same, or null when the scene has none
        ECS::Entities *StoreIfAny()
        {
            const Scene *const scene = SceneManager::GetCurScene();
            return scene != nullptr ? scene->GetEntities() : nullptr;
        }

        std::vector<ECS::ComponentId> TypesNamed(const sol::variadic_args &names, const std::string_view caller)
        {
            std::vector<ECS::ComponentId> types;
            for (const auto name : names)
            {
                if (name.get_type() != sol::type::string)
                {
                    Raise(caller, "expected component names");
                }
                types.push_back(TypeNamed(name.as<std::string>(), caller));
            }
            return types;
        }

        /// Those that have all the components named, which must be one at least
        std::vector<ECS::Entity> EntitiesWith(const sol::variadic_args &names, const std::string_view caller,
                                              const std::size_t most = static_cast<std::size_t>(-1))
        {
            const std::vector<ECS::ComponentId> types = TypesNamed(names, caller);
            if (types.empty())
            {
                Raise(caller, "expected the name of a component");
            }
            const ECS::Entities *const store = StoreIfAny();
            return store != nullptr ? store->With(types, most) : std::vector<ECS::Entity>{};
        }

        ECS::EntityTemplate TemplateOf(const sol::stack_object &components, const std::string_view caller)
        {
            ECS::EntityTemplate with;
            if (const auto error = ReadEntityTemplate(components.lua_state(), components.stack_index(), with))
            {
                Raise(caller, *error);
            }
            return with;
        }

        void Check(const ECS::AttachProblem problem, const std::string_view caller)
        {
            if (problem != ECS::AttachProblem::None)
            {
                Raise(caller, std::format("Parent: {}", ECS::ToString(problem)));
            }
        }

        /// What Entities.Create makes: with a Parent, at the place that gives it
        ECS::EntityTemplate PlacedTemplateOf(const sol::stack_object &components, const ECS::Entities &store,
                                             const std::string_view caller)
        {
            ECS::EntityTemplate with = TemplateOf(components, caller);
            Check(ECS::Place(with, store), caller);
            return with;
        }

        /// What Entities.Spawn makes: `count` of a prefab, their roots changed by the table of components at `components`, if
        /// there is one
        std::vector<ECS::Entity> SpawnPrefab(const sol::stack_object &prefab, const int components, const lua_Integer count,
                                             const std::string_view caller)
        {
            Scene *const scene = SceneManager::GetCurScene();
            if (scene == nullptr)
            {
                Raise(caller, "no scene is loaded");
            }
            std::string name;
            if (prefab.is<PrefabHandle>())
            {
                name = prefab.as<PrefabHandle>().GetUUID().ToString();
            }
            else if (prefab.get_type() == sol::type::string)
            {
                name = prefab.as<std::string>();
            }
            else
            {
                Raise(caller, "expected a Prefab, a res:// path or a UUID");
            }
            if (count < 0 || count > 1'000'000)
            {
                Raise(caller, "the count must be from 0 to 1000000");
            }
            const auto found = scene->GetEntityPrefab(name, caller);
            ECS::EntityTemplate root = found->Root();
            if (lua_State *const L = prefab.lua_state(); !lua_isnoneornil(L, components))
            {
                if (const auto error = ReadEntityTemplate(L, components, root))
                {
                    Raise(caller, *error);
                }
            }
            auto spawned = found->Spawn(scene->GetOrCreateEntities(), std::move(root), static_cast<std::size_t>(count));
            Check(spawned ? ECS::AttachProblem::None : spawned.error(), caller);
            return std::move(*spawned);
        }

        ECS::Position PointOf(const Math::Vector3 &v) { return {v.x, v.y, v.z}; }

        float Distance(const float value, const std::string_view caller)
        {
            if (!(value >= 0.0f))
            {
                Raise(caller, "the distance must be a number from 0 on");
            }
            return value;
        }

        void BindQueries(sol::table table)
        {
            table.set_function("Near", [](const Math::Vector3 &point, const float radius, const sol::variadic_args names)
            {
                constexpr std::string_view caller = "Entities.Near";
                const std::vector<ECS::ComponentId> types = TypesNamed(names, caller);
                std::vector<lua_Integer> handles;
                if (const ECS::Entities *const store = StoreIfAny())
                {
                    for (const ECS::NearEntity &one : ECS::Near(*store, PointOf(point), Distance(radius, caller), types))
                    {
                        handles.push_back(EntityToLua(one.entity));
                    }
                }
                return sol::as_table(std::move(handles));
            });
            table.set_function("Nearest", [](const Math::Vector3 &point, const float radius, const sol::variadic_args names)
                                              -> std::tuple<sol::optional<lua_Integer>, sol::optional<float>>
            {
                constexpr std::string_view caller = "Entities.Nearest";
                const std::vector<ECS::ComponentId> types = TypesNamed(names, caller);
                const ECS::Entities *const store = StoreIfAny();
                const auto found = store != nullptr ? ECS::Near(*store, PointOf(point), Distance(radius, caller), types, 1)
                                                    : std::vector<ECS::NearEntity>{};
                if (found.empty())
                {
                    return {sol::nullopt, sol::nullopt};
                }
                return {EntityToLua(found.front().entity), found.front().distance};
            });
            table.set_function("Raycast", [](const Math::Vector3 &from, const Math::Vector3 &direction, const float distance,
                                             const sol::variadic_args names)
                                              -> std::tuple<sol::optional<lua_Integer>, sol::optional<float>, sol::optional<Math::Vector3>>
            {
                constexpr std::string_view caller = "Entities.Raycast";
                const std::vector<ECS::ComponentId> types = TypesNamed(names, caller);
                const ECS::Entities *const store = StoreIfAny();
                const auto hit = store != nullptr ? ECS::Raycast(*store, PointOf(from), PointOf(direction), Distance(distance, caller), types)
                                                  : std::nullopt;
                if (!hit)
                {
                    return {sol::nullopt, sol::nullopt, sol::nullopt};
                }
                return {EntityToLua(hit->entity), hit->distance, Math::Vector3(hit->point.x, hit->point.y, hit->point.z)};
            });
        }

        void BindStore(sol::state &lua)
        {
            // An entity is an integer: what chunk.entities holds
            lua["Entities"] = lua.create_table_with(
                "Create", [](const sol::stack_object &components)
                {
                    constexpr std::string_view caller = "Entities.Create";
                    ECS::Entities &store = Store(caller); // first: it loads the systems' component types
                    return EntityToLua(store.Create(PlacedTemplateOf(components, store, caller)));
                },
                "CreateMany", [](const sol::stack_object &components, const lua_Integer count)
                {
                    constexpr std::string_view caller = "Entities.CreateMany";
                    if (count < 0 || count > 1'000'000)
                    {
                        Raise(caller, "the count must be from 0 to 1000000");
                    }
                    ECS::Entities &store = Store(caller);
                    std::vector<ECS::Entity> made;
                    store.Create(PlacedTemplateOf(components, store, caller), static_cast<std::size_t>(count), &made);
                    std::vector<lua_Integer> handles;
                    handles.reserve(made.size());
                    std::ranges::transform(made, std::back_inserter(handles), &EntityToLua);
                    return sol::as_table(std::move(handles));
                },
                // A prefab's objects as entities. The components change those of its root.
                "Spawn", [](const sol::stack_object &prefab, const sol::variadic_args components)
                { return EntityToLua(SpawnPrefab(prefab, components.stack_index(), 1, "Entities.Spawn").front()); },
                "SpawnMany", [](const sol::stack_object &prefab, const sol::stack_object &components, const lua_Integer count)
                {
                    std::vector<lua_Integer> handles;
                    std::ranges::transform(SpawnPrefab(prefab, components.stack_index(), count, "Entities.SpawnMany"),
                                           std::back_inserter(handles), &EntityToLua);
                    return sol::as_table(std::move(handles));
                },
                "Destroy", [](const lua_Integer entity)
                {
                    ECS::Entities *const store = StoreIfAny();
                    return store != nullptr && store->Destroy(EntityFromLua(entity));
                },
                "IsAlive", [](const lua_Integer entity)
                {
                    const ECS::Entities *const store = StoreIfAny();
                    return store != nullptr && store->IsAlive(EntityFromLua(entity));
                },
                "Get", [](sol::this_state L, const lua_Integer entity, const std::string &typeName)
                {
                    const ECS::ComponentId type = TypeNamed(typeName, "Entities.Get");
                    const ECS::Entities *const store = StoreIfAny();
                    const void *const value = store != nullptr ? store->Get(EntityFromLua(entity), type) : nullptr;
                    if (value == nullptr)
                    {
                        lua_pushnil(L);
                    }
                    else
                    {
                        PushComponentValue(L, ECS::ComponentTypes::Get(type), static_cast<const std::byte *>(value));
                    }
                    return sol::object(sol::stack_object(L, -1));
                },
                "Set", [](const lua_Integer entity, const std::string &typeName, const sol::stack_object &value)
                {
                    constexpr std::string_view caller = "Entities.Set";
                    const ECS::ComponentId type = TypeNamed(typeName, caller);
                    const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(type);
                    std::vector<std::byte> bytes = desc.defaults;
                    if (const auto error = ReadComponentValue(value.lua_state(), value.stack_index(), desc, bytes.data()))
                    {
                        Raise(caller, *error);
                    }
                    ECS::Entities *const store = StoreIfAny();
                    if (store != nullptr && type == ECS::IdOf<ECS::Parent>() && store->IsAlive(EntityFromLua(entity)))
                    {
                        ECS::Parent parent;
                        std::memcpy(&parent, bytes.data(), sizeof(parent));
                        Check(ECS::Attach(*store, EntityFromLua(entity), parent), caller);
                        return true;
                    }
                    return store != nullptr && store->Set(EntityFromLua(entity), type, bytes);
                },
                "Remove", [](const lua_Integer entity, const std::string &typeName)
                {
                    const ECS::ComponentId type = TypeNamed(typeName, "Entities.Remove");
                    ECS::Entities *const store = StoreIfAny();
                    return store != nullptr && store->Remove(EntityFromLua(entity), type);
                },
                // The first entity that has all the components named, or nil
                "First", [](const sol::variadic_args names) -> sol::optional<lua_Integer>
                {
                    const std::vector<ECS::Entity> found = EntitiesWith(names, "Entities.First", 1);
                    return found.empty() ? sol::nullopt : sol::optional<lua_Integer>(EntityToLua(found.front()));
                },
                "All", [](const sol::variadic_args names)
                {
                    std::vector<lua_Integer> handles;
                    std::ranges::transform(EntitiesWith(names, "Entities.All"), std::back_inserter(handles), &EntityToLua);
                    return sol::as_table(std::move(handles));
                },
                // Of all entities, or of those that have all the components named
                "Count", [](const sol::variadic_args names)
                {
                    const std::vector<ECS::ComponentId> types = TypesNamed(names, "Entities.Count");
                    const ECS::Entities *const store = StoreIfAny();
                    return store == nullptr ? lua_Integer{0}
                                            : static_cast<lua_Integer>(types.empty() ? store->Count() : store->CountWith(types));
                });
        }
    }

    void BindEntities(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();
        BindStore(lua);
        BindQueries(lua["Entities"]);
        using Rendering::Crowd;
        using CrowdRef = ComponentRef<Crowd>;
        BindComponentType<Crowd>(
            lua, "Crowd",
            "Spawn", [](const CrowdRef &c, const int count, const sol::optional<Math::Vector3> position)
            {
                return static_cast<std::int64_t>(
                    c.Pin()->Spawn(count, position ? std::optional(*position) : std::nullopt));
            },
            "Clear", Forward<CrowdRef, &Crowd::Clear>(),
            "GetCount", [](const CrowdRef &c) { return static_cast<std::int64_t>(c.Pin()->GetCount()); },
            // What entities spawned from now on start with: a type's name, and the fields to change from its defaults (or
            // from what was set before)
            "SetComponent", [](const CrowdRef &c, const std::string &typeName, const sol::variadic_args fields)
            {
                constexpr std::string_view caller = "Crowd:SetComponent";
                const ECS::ComponentId type = TypeNamed(typeName, caller);
                const auto crowd = c.Pin();
                std::vector<std::byte> value = crowd->GetComponent(type);
                if (const auto error = ReadComponentValue(fields.lua_state(), fields.stack_index(),
                                                          ECS::ComponentTypes::Get(type), value.data()))
                {
                    Raise(caller, *error);
                }
                crowd->SetComponent(type, value);
            },

            "SetStartCount", Forward<CrowdRef, &Crowd::SetStartCount>(),
            "GetStartCount", Forward<CrowdRef, &Crowd::GetStartCount>(),
            "SetMaxCount", Forward<CrowdRef, &Crowd::SetMaxCount>(),
            "GetMaxCount", Forward<CrowdRef, &Crowd::GetMaxCount>(),
            "SetArea", Forward<CrowdRef, &Crowd::SetArea>(),
            "GetArea", [](const CrowdRef &c) { return Math::Vector3(c.Pin()->GetArea()); },
            "SetVelocity", Forward<CrowdRef, &Crowd::SetVelocity>(),
            "GetVelocity", [](const CrowdRef &c) { return Math::Vector3(c.Pin()->GetVelocity()); },
            "SetVelocitySpread", Forward<CrowdRef, &Crowd::SetVelocitySpread>(),
            "GetVelocitySpread", [](const CrowdRef &c) { return Math::Vector3(c.Pin()->GetVelocitySpread()); },
            "SetLifetime", Forward<CrowdRef, &Crowd::SetLifetime>(),
            "GetLifetime", Forward<CrowdRef, &Crowd::GetLifetime>(),
            "SetComponents", Forward<CrowdRef, &Crowd::SetComponents>(),
            "GetComponents", [](const CrowdRef &c) { return std::string(c.Pin()->GetComponents()); },
            "SetSeed", Forward<CrowdRef, &Crowd::SetSeed>(),
            "GetSeed", Forward<CrowdRef, &Crowd::GetSeed>(),

            // What each is drawn as: as MeshRenderer:SetMesh takes it; nil for sprites
            "SetMesh", [](const CrowdRef &c, const sol::object &mesh)
            { c.Pin()->SetMesh(MeshArgumentOrThrow(mesh, "Crowd:SetMesh")); },
            "GetMesh", [](const CrowdRef &c) -> sol::optional<std::string>
            {
                const auto crowd = c.Pin();
                return crowd->GetMesh() ? sol::optional<std::string>(MeshNameForLua(*crowd->GetMesh())) : sol::nullopt;
            },
            // Slot i (1-based), one a submesh: a .mat file's path; nil empties the slot (drawn lit white)
            "SetMaterial", [](const CrowdRef &c, const std::int64_t index, const sol::optional<std::string> path)
            {
                const std::size_t slot = MaterialSlot(index, "Crowd:SetMaterial");
                const auto crowd = c.Pin();
                crowd->SetMaterial(slot, path ? LoadMaterialOrThrow(*path, "Crowd:SetMaterial") : nullptr);
            },
            "GetMaterial", [](const CrowdRef &c, const std::int64_t index)
            { return MaterialPathOrNil(c.Pin()->GetMaterial(MaterialSlot(index, "Crowd:GetMaterial"))); },
            "SetFaceVelocity", Forward<CrowdRef, &Crowd::SetFaceVelocity>(),
            "GetFaceVelocity", Forward<CrowdRef, &Crowd::GetFaceVelocity>(),
            // An image file; nil for the colour alone. One that doesn't load is an error
            "SetTexture", [](const CrowdRef &c, const sol::optional<std::string> path)
            { c.Pin()->SetTexture(path ? LoadTextureOrThrow(*path, "Crowd:SetTexture") : nullptr); },
            "SetColor", Forward<CrowdRef, &Crowd::SetColor>(),
            "GetColor", [](const CrowdRef &c) { return Common::Color(c.Pin()->GetColor()); },
            "SetSize", Forward<CrowdRef, &Crowd::SetSize>(),
            "GetSize", [](const CrowdRef &c) { return Math::Vector2(c.Pin()->GetSize()); },
            // "Camera", "Upright" or "Ground"
            "SetFacing", [](const CrowdRef &c, const std::string &name)
            { c.Pin()->SetFacing(ParseName<Rendering::CrowdFacing>(name, "Crowd:SetFacing")); },
            "GetFacing", [](const CrowdRef &c) { return NameOf(c.Pin()->GetFacing()); },
            // "Cutout", "Alpha" or "Additive"
            "SetBlendMode", [](const CrowdRef &c, const std::string &name)
            { c.Pin()->SetBlendMode(ParseName<Rendering::CrowdBlend>(name, "Crowd:SetBlendMode")); },
            "GetBlendMode", [](const CrowdRef &c) { return NameOf(c.Pin()->GetBlendMode()); },
            "SetSortingOrder", Forward<CrowdRef, &Crowd::SetSortingOrder>(),
            "GetSortingOrder", Forward<CrowdRef, &Crowd::GetSortingOrder>()
        );
    }
}

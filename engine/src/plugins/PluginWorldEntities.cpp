// The world table's entities and crowds (n2plugin.h; docs/entities.html#plugins): the store of a scene, used from a component's
// callback. A system gets its chunk instead (PluginEntities.cpp).

#include "PluginWorldInternal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityPrefab.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/io/AssetIds.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/rendering/Crowd.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using namespace Detail;
        using ECS::ComponentId;
        using ECS::Entity;

        Entity Of(const n2_entity entity) { return {entity.slot, entity.generation}; }

        /// The type's description, or null for a number nobody has
        const ECS::ComponentDesc *Describe(const n2_entity_type type)
        {
            try
            {
                return &ECS::ComponentTypes::Get(ComponentId{type});
            }
            catch (const std::out_of_range &)
            {
                return nullptr;
            }
        }

        std::span<const std::byte> BytesOf(const ECS::ComponentDesc &desc, const void *value)
        {
            return value == nullptr ? std::span<const std::byte>(desc.defaults)
                                    : std::span(static_cast<const std::byte *>(value), desc.size);
        }

        int ResolveScene(const char *function, const n2_object handle, Scene *&scene)
        {
            GameObject::Ptr object;
            if (const int code = Resolve(function, handle, object); code != N2_OK)
            {
                return code;
            }
            scene = object->GetScene();
            return scene != nullptr ? N2_OK : N2_BAD_VALUE;
        }

        /// The store of the scene when it has `entity`
        int ResolveEntity(const char *function, const n2_object handle, const n2_entity entity, ECS::Entities *&store)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene(function, handle, scene); code != N2_OK)
            {
                return code;
            }
            store = scene->GetEntities();
            return store != nullptr && store->IsAlive(Of(entity)) ? N2_OK : N2_GONE;
        }

        int CodeOf(const ECS::AttachProblem problem)
        {
            return problem == ECS::AttachProblem::None         ? N2_OK
                   : problem == ECS::AttachProblem::ParentGone ? N2_GONE
                                                               : N2_BAD_VALUE;
        }

        /// False for a type that is not registered
        bool AddValues(ECS::EntityTemplate &with, const std::span<const n2_entity_value> values)
        {
            for (const n2_entity_value &value : values)
            {
                const ECS::ComponentDesc *desc = Describe(value.type);
                if (desc == nullptr)
                {
                    return false;
                }
                with.With(ComponentId{value.type}, BytesOf(*desc, value.value));
            }
            return true;
        }

        int CreateEntities(void *, const n2_object beside, const n2_entity_value *values, const std::uint32_t valueCount,
                           const std::uint32_t count, n2_entity *created)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene("create_entities", beside, scene); code != N2_OK)
            {
                return code;
            }
            if (valueCount > 0 && values == nullptr)
            {
                return N2_BAD_VALUE;
            }
            return Guarded("create_entities", [&]
            {
                ECS::EntityTemplate with;
                if (!AddValues(with, std::span(values, valueCount)))
                {
                    return N2_BAD_VALUE;
                }
                ECS::Entities &entities = scene->GetOrCreateEntities();
                if (const ECS::AttachProblem problem = ECS::Place(with, entities); problem != ECS::AttachProblem::None)
                {
                    return CodeOf(problem);
                }
                std::vector<Entity> made;
                entities.Create(with, count, created != nullptr ? &made : nullptr);
                for (std::size_t i = 0; i < made.size(); ++i)
                {
                    created[i] = {made[i].slot, made[i].generation};
                }
                return N2_OK;
            });
        }

        int SpawnEntities(void *, const n2_object beside, const char *prefab, const n2_entity_value *values,
                          const std::uint32_t valueCount, const std::uint32_t count, n2_entity *created)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene("spawn_entities", beside, scene); code != N2_OK)
            {
                return code;
            }
            if (prefab == nullptr || (valueCount > 0 && values == nullptr))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("spawn_entities", [&]
            {
                const auto found = scene->GetEntityPrefab(prefab, "spawn_entities");
                ECS::EntityTemplate root = found->Root();
                if (!AddValues(root, std::span(values, valueCount)))
                {
                    return N2_BAD_VALUE;
                }
                const auto made = found->Spawn(scene->GetOrCreateEntities(), std::move(root), count);
                if (!made)
                {
                    return CodeOf(made.error());
                }
                for (std::size_t i = 0; created != nullptr && i < made->size(); ++i)
                {
                    created[i] = {(*made)[i].slot, (*made)[i].generation};
                }
                return N2_OK;
            });
        }

        int DestroyEntity(void *, const n2_object beside, const n2_entity entity)
        {
            ECS::Entities *store = nullptr;
            if (const int code = ResolveEntity("destroy_entity", beside, entity, store); code != N2_OK)
            {
                return code;
            }
            return Guarded("destroy_entity", [&] { return store->Destroy(Of(entity)) ? N2_OK : N2_GONE; });
        }

        int GetEntityValue(void *, const n2_object beside, const n2_entity entity, const n2_entity_type type, void *value)
        {
            ECS::Entities *store = nullptr;
            if (const int code = ResolveEntity("get_entity_value", beside, entity, store); code != N2_OK)
            {
                return code;
            }
            const ECS::ComponentDesc *desc = Describe(type);
            if (desc == nullptr || value == nullptr)
            {
                return N2_BAD_VALUE;
            }
            const void *found = store->Get(Of(entity), ComponentId{type});
            if (found == nullptr)
            {
                return N2_NO_FIELD;
            }
            std::memcpy(value, found, desc->size);
            return N2_OK;
        }

        int SetEntityValue(void *, const n2_object beside, const n2_entity entity, const n2_entity_type type,
                           const void *value)
        {
            ECS::Entities *store = nullptr;
            if (const int code = ResolveEntity("set_entity_value", beside, entity, store); code != N2_OK)
            {
                return code;
            }
            const ECS::ComponentDesc *desc = Describe(type);
            if (desc == nullptr)
            {
                return N2_BAD_VALUE;
            }
            return Guarded("set_entity_value", [&]
            {
                if (ComponentId{type} == ECS::IdOf<ECS::Parent>())
                {
                    ECS::Parent parent;
                    if (value != nullptr)
                    {
                        std::memcpy(&parent, value, sizeof(parent));
                    }
                    return CodeOf(ECS::Attach(*store, Of(entity), parent));
                }
                return store->Set(Of(entity), ComponentId{type}, BytesOf(*desc, value)) ? N2_OK : N2_GONE;
            });
        }

        int RemoveEntityValue(void *, const n2_object beside, const n2_entity entity, const n2_entity_type type)
        {
            ECS::Entities *store = nullptr;
            if (const int code = ResolveEntity("remove_entity_value", beside, entity, store); code != N2_OK)
            {
                return code;
            }
            if (Describe(type) == nullptr)
            {
                return N2_BAD_VALUE;
            }
            return Guarded("remove_entity_value",
                           [&] { return store->Remove(Of(entity), ComponentId{type}) ? N2_OK : N2_NO_FIELD; });
        }

        int CountEntities(void *, const n2_object beside, const n2_entity_type *types, const std::uint32_t typeCount,
                          std::uint64_t *count)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene("count_entities", beside, scene); code != N2_OK)
            {
                return code;
            }
            if (count == nullptr || (typeCount > 0 && types == nullptr))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("count_entities", [&]
            {
                std::vector<ComponentId> wanted;
                for (const n2_entity_type type : std::span(types, typeCount))
                {
                    if (Describe(type) == nullptr)
                    {
                        return N2_BAD_VALUE;
                    }
                    wanted.push_back({type});
                }
                const ECS::Entities *store = scene->GetEntities();
                *count = store != nullptr ? store->CountWith(wanted) : 0;
                return N2_OK;
            });
        }

        int FindEntities(void *, const n2_object beside, const n2_entity_type *types, const std::uint32_t typeCount,
                         n2_entity *entities, const std::uint64_t capacity, std::uint64_t *count)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene("find_entities", beside, scene); code != N2_OK)
            {
                return code;
            }
            if (count == nullptr || types == nullptr || typeCount == 0 || (capacity > 0 && entities == nullptr))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("find_entities", [&]
            {
                std::vector<ComponentId> wanted;
                for (const n2_entity_type type : std::span(types, typeCount))
                {
                    if (Describe(type) == nullptr)
                    {
                        return N2_BAD_VALUE;
                    }
                    wanted.push_back({type});
                }
                const ECS::Entities *const store = scene->GetEntities();
                *count = store != nullptr ? store->CountWith(wanted) : 0;
                if (store != nullptr && capacity > 0)
                {
                    for (const ECS::Entity &entity : store->With(wanted, static_cast<std::size_t>(std::min(capacity, *count))))
                    {
                        *entities++ = {entity.slot, entity.generation};
                    }
                }
                return N2_OK;
            });
        }

        /// The components of these numbers; false when one is nobody's
        bool ReadTypes(const n2_entity_type *types, const std::uint32_t count, std::vector<ComponentId> &out)
        {
            for (const n2_entity_type type : std::span(types, count))
            {
                if (Describe(type) == nullptr)
                {
                    return false;
                }
                out.push_back({type});
            }
            return true;
        }

        ECS::Position PointOf(const double *point)
        {
            return {static_cast<float>(point[0]), static_cast<float>(point[1]), static_cast<float>(point[2])};
        }

        int FindEntitiesNear(void *, const n2_object beside, const double *point, const double radius, const n2_entity_type *types,
                             const std::uint32_t typeCount, n2_near_entity *found, const std::uint64_t capacity, std::uint64_t *count)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene("find_entities_near", beside, scene); code != N2_OK)
            {
                return code;
            }
            if (point == nullptr || count == nullptr || !(radius >= 0.0) || (typeCount > 0 && types == nullptr) ||
                (capacity > 0 && found == nullptr))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("find_entities_near", [&]
            {
                std::vector<ComponentId> wanted;
                if (!ReadTypes(types, typeCount, wanted))
                {
                    return N2_BAD_VALUE;
                }
                *count = 0;
                if (const ECS::Entities *const store = scene->GetEntities())
                {
                    const auto all = ECS::Near(*store, PointOf(point), static_cast<float>(radius), wanted);
                    *count = all.size();
                    for (std::size_t i = 0; i < all.size() && i < capacity; ++i)
                    {
                        found[i] = {{all[i].entity.slot, all[i].entity.generation}, all[i].distance};
                    }
                }
                return N2_OK;
            });
        }

        int RaycastEntities(void *, const n2_object beside, const double *from, const double *direction, const double maxDistance,
                            const n2_entity_type *types, const std::uint32_t typeCount, n2_entity *entity, double *distance,
                            double *point)
        {
            Scene *scene = nullptr;
            if (const int code = ResolveScene("raycast_entities", beside, scene); code != N2_OK)
            {
                return code;
            }
            if (from == nullptr || direction == nullptr || entity == nullptr || !(maxDistance >= 0.0) ||
                (typeCount > 0 && types == nullptr))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("raycast_entities", [&]
            {
                std::vector<ComponentId> wanted;
                if (!ReadTypes(types, typeCount, wanted))
                {
                    return N2_BAD_VALUE;
                }
                const ECS::Entities *const store = scene->GetEntities();
                const auto hit = store != nullptr ? ECS::Raycast(*store, PointOf(from), PointOf(direction),
                                                                 static_cast<float>(maxDistance), wanted)
                                                  : std::nullopt;
                const ECS::EntityRayHit met = hit.value_or(ECS::EntityRayHit{});
                *entity = {met.entity.slot, met.entity.generation};
                if (distance != nullptr)
                {
                    *distance = met.distance;
                }
                if (point != nullptr)
                {
                    point[0] = met.point.x;
                    point[1] = met.point.y;
                    point[2] = met.point.z;
                }
                return N2_OK;
            });
        }

        // ----- crowds -----

        int ResolveCrowd(const char *function, const n2_component_handle handle, Rendering::Crowd *&crowd)
        {
            Component *component = nullptr;
            if (const int code = Resolve(function, handle, component); code != N2_OK)
            {
                return code;
            }
            crowd = dynamic_cast<Rendering::Crowd *>(component);
            return crowd != nullptr ? N2_OK : N2_BAD_VALUE;
        }

        int CrowdSpawn(void *, const n2_component_handle handle, const std::uint32_t count, const double *position,
                       std::uint32_t *spawned)
        {
            Rendering::Crowd *crowd = nullptr;
            if (const int code = ResolveCrowd("crowd_spawn", handle, crowd); code != N2_OK)
            {
                return code;
            }
            std::optional<Math::Vector3> at;
            if (position != nullptr && !ReadVector(position, at.emplace()))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("crowd_spawn", [&]
            {
                const int wanted = static_cast<int>(
                    std::min(count, static_cast<std::uint32_t>(Rendering::Crowd::kMaxCountLimit)));
                const std::size_t made = crowd->Spawn(wanted, at);
                if (spawned != nullptr)
                {
                    *spawned = static_cast<std::uint32_t>(made);
                }
                return N2_OK;
            });
        }

        int CrowdClear(void *, const n2_component_handle handle)
        {
            Rendering::Crowd *crowd = nullptr;
            if (const int code = ResolveCrowd("crowd_clear", handle, crowd); code != N2_OK)
            {
                return code;
            }
            return Guarded("crowd_clear", [&]
            {
                crowd->Clear();
                return N2_OK;
            });
        }

        int CrowdCount(void *, const n2_component_handle handle, std::uint64_t *count)
        {
            Rendering::Crowd *crowd = nullptr;
            if (const int code = ResolveCrowd("crowd_count", handle, crowd); code != N2_OK)
            {
                return code;
            }
            if (count == nullptr)
            {
                return N2_BAD_VALUE;
            }
            *count = crowd->GetCount();
            return N2_OK;
        }

        int CrowdSetValue(void *, const n2_component_handle handle, const n2_entity_type type, const void *value)
        {
            Rendering::Crowd *crowd = nullptr;
            if (const int code = ResolveCrowd("crowd_set_value", handle, crowd); code != N2_OK)
            {
                return code;
            }
            const ECS::ComponentDesc *desc = Describe(type);
            if (desc == nullptr)
            {
                return N2_BAD_VALUE;
            }
            return Guarded("crowd_set_value", [&]
            {
                crowd->SetComponent(ComponentId{type}, BytesOf(*desc, value));
                return N2_OK;
            });
        }

        int FindAsset(void *, const char *text, n2_asset_id *asset)
        {
            if (const int code = Now("find_asset"); code != N2_OK)
            {
                return code;
            }
            if (text == nullptr || asset == nullptr)
            {
                return N2_BAD_VALUE;
            }
            return Guarded("find_asset", [&]
            {
                const std::optional<Math::UUID> uuid = IO::AssetIdFromText(text);
                if (!uuid)
                {
                    return N2_GONE;
                }
                std::memcpy(asset->bytes, uuid->GetBytes().data(), sizeof(asset->bytes));
                return N2_OK;
            });
        }
    }

    void Detail::AddEntities(n2_world &world)
    {
        world.find_asset = &FindAsset;
        world.create_entities = &CreateEntities;
        world.destroy_entity = &DestroyEntity;
        world.get_entity_value = &GetEntityValue;
        world.set_entity_value = &SetEntityValue;
        world.remove_entity_value = &RemoveEntityValue;
        world.spawn_entities = &SpawnEntities;
        world.count_entities = &CountEntities;
        world.find_entities = &FindEntities;
        world.find_entities_near = &FindEntitiesNear;
        world.raycast_entities = &RaycastEntities;
        world.crowd_spawn = &CrowdSpawn;
        world.crowd_clear = &CrowdClear;
        world.crowd_count = &CrowdCount;
        world.crowd_set_value = &CrowdSetValue;
    }
}

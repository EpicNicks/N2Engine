// The world table's functions that make and move objects (n2plugin.h; docs/scripting-lua.html#native-spawn)

#include "PluginWorldInternal.hpp"

#include <memory>
#include <optional>
#include <string>

#include "engine/GameObjectScene.hpp"
#include "engine/Layers.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/prefabs/PrefabSpawn.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using namespace Detail;

        /// Where a new object goes: under a live parent, or in the scene of `beside`
        int ResolvePlace(const char *function, const n2_object beside, const n2_object parentHandle, GameObject::Ptr &parent,
                         Scene *&scene)
        {
            if (parentHandle != 0)
            {
                if (const int code = Resolve(function, parentHandle, parent); code != N2_OK)
                {
                    return code;
                }
                // What is added to an object being destroyed would be destroyed with it, or outlive it
                return parent->IsDestroyed() ? N2_GONE : N2_OK;
            }
            GameObject::Ptr object;
            if (const int code = Resolve(function, beside, object); code != N2_OK)
            {
                return code;
            }
            scene = object->GetScene();
            return scene != nullptr ? N2_OK : N2_BAD_VALUE;
        }

        int CreateObject(void *, const n2_object beside, const n2_object parentHandle, const char *name, n2_object *created)
        {
            GameObject::Ptr parent;
            Scene *scene = nullptr;
            if (const int code = ResolvePlace("create_object", beside, parentHandle, parent, scene); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (created == nullptr || !ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("create_object", [&]
            {
                const GameObject::Ptr object = GameObject::Create(wanted);
                object->CreatePositionable();
                if (parent)
                {
                    if (!parent->CanAddChild(object))
                    {
                        return N2_BAD_VALUE; // too deep
                    }
                    parent->AddChild(object, false);
                }
                else
                {
                    scene->AddRootGameObject(object);
                }
                *created = HandleOf(*object);
                return N2_OK;
            });
        }

        int InstantiatePrefab(void *, const n2_object beside, const n2_object parentHandle, const char *prefab,
                              const double *position, const double *rotation, n2_object *created)
        {
            PrefabSpawn::Placement placement;
            if (const int code = ResolvePlace("instantiate_prefab", beside, parentHandle, placement.parent, placement.scene);
                code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (created == nullptr || !ReadName(prefab, wanted))
            {
                return N2_BAD_VALUE;
            }
            if (position != nullptr && !ReadVector(position, placement.position.emplace()))
            {
                return N2_BAD_VALUE;
            }
            if (rotation != nullptr && !ReadRotation(rotation, placement.rotation.emplace()))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("instantiate_prefab", [&]
            {
                *created = HandleOf(*PrefabSpawn::Spawn(PrefabSpawn::Resolve(wanted), placement));
                return N2_OK;
            });
        }

        int SetParent(void *, const n2_object handle, const n2_object parentHandle, const std::int32_t keepWorld)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("set_parent", handle, object); code != N2_OK)
            {
                return code;
            }
            GameObject::Ptr parent;
            if (parentHandle != 0)
            {
                if (const int code = Resolve("set_parent", parentHandle, parent); code != N2_OK)
                {
                    return code;
                }
                for (GameObject::Ptr above = parent; above; above = above->GetParent())
                {
                    if (above == object)
                    {
                        return N2_BAD_VALUE; // under itself or its own child
                    }
                }
                if (!parent->CanAddChild(object))
                {
                    return N2_BAD_VALUE;
                }
            }
            // Later: under an inactive parent, or out of one, components are enabled or disabled
            Defer([child = std::weak_ptr<GameObject>(object), under = std::weak_ptr<GameObject>(parent),
                   root = parent == nullptr, keepWorld]
                  {
                      const GameObject::Ptr moved = child.lock();
                      const GameObject::Ptr target = under.lock();
                      if (moved && !moved->IsDestroyed() && (root || (target && !target->IsDestroyed())))
                      {
                          moved->SetParent(target, keepWorld != 0);
                      }
                  });
            return N2_OK;
        }

        int SetName(void *, const n2_object handle, const char *name)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("set_name", handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (!ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            object->SetName(wanted);
            return N2_OK;
        }

        int SetTag(void *, const n2_object handle, const char *tag)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("set_tag", handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (!ReadName(tag, wanted))
            {
                return N2_BAD_VALUE;
            }
            object->SetTag(wanted);
            return N2_OK;
        }

        int GetLayer(void *, const n2_object handle, std::int32_t *layer)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("get_layer", handle, object); code != N2_OK)
            {
                return code;
            }
            if (layer == nullptr)
            {
                return N2_BAD_VALUE;
            }
            *layer = object->GetLayer();
            return N2_OK;
        }

        int SetLayer(void *, const n2_object handle, const std::int32_t layer, const std::int32_t recursive)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("set_layer", handle, object); code != N2_OK)
            {
                return code;
            }
            if (!Layers::IsValid(layer))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("set_layer", [&]
            {
                if (recursive != 0)
                {
                    object->SetLayerRecursive(layer);
                }
                else
                {
                    object->SetLayer(layer);
                }
                return N2_OK;
            });
        }
    }

    void Detail::AddSpawning(n2_world &world)
    {
        world.create_object = &CreateObject;
        world.instantiate_prefab = &InstantiatePrefab;
        world.set_parent = &SetParent;
        world.set_name = &SetName;
        world.set_tag = &SetTag;
        world.get_layer = &GetLayer;
        world.set_layer = &SetLayer;
    }
}

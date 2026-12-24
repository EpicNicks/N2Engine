#include "engine/ecs/EntityObject.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntitiesSnapshot.hpp"
#include "engine/ecs/EntityJson.hpp"
#include "engine/ecs/EntityPrefab.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/prefabs/PrefabFile.hpp"
#include "engine/prefabs/PrefabSpawn.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/sceneManagement/Scene.hpp"

namespace N2Engine::ECS
{
    EntityObject::EntityObject(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        RegisterMember(NAMEOF(_components), _components)
            .Tooltip("The entity's components: an object with a value for each name, such as {\"Heat\": {\"degrees\": 50}}");
    }

    namespace
    {
        using NoteLoss = EntityPrefab::NoteLoss;

        Look LookOf(const Rendering::MeshRenderer &renderer, const NoteLoss &lost)
        {
            const auto id = [](const auto &asset) { return asset ? asset->GetUUID() : Math::UUID::ZERO; };
            const auto &materials = renderer.GetMaterials();
            if (materials.size() > Look::kMaterials)
            {
                lost("materials after the fourth", renderer.GetGameObject());
            }
            const auto material = [&](const std::size_t slot)
            { return slot < materials.size() ? id(materials[slot]) : Math::UUID::ZERO; };
            return {id(renderer.GetMesh()), material(0), material(1), material(2), material(3)};
        }

        Sprite SpriteOf(const Rendering::Sprite2D &from, const NoteLoss &lost)
        {
            const auto notKept = [&](const bool there, const char *what)
            {
                if (there)
                {
                    lost(std::format("Sprite2D's {}", what), from.GetGameObject());
                }
            };
            const bool circle = from.GetShape() == Rendering::Shape2D::Circle;
            notKept(!circle && from.GetShape() != Rendering::Shape2D::Rect, "shape (a Sprite is a rectangle or a circle)");
            notKept(from.GetOutline() > 0.0f, "outline");
            notKept(from.GetSaturation() != 1.0f || from.GetFlash().a > 0.0f, "saturation and flash");
            notKept(from.GetBlendMode() == Rendering::SpriteBlend::Multiply, "Multiply blending");
            notKept(from.GetShader() != nullptr, "shader");
            const auto two = [](const Math::Vector2 &v) { return Sprite::Two{v.x, v.y}; };
            return {.texture = from.GetTexture() ? from.GetTexture()->GetUUID() : Math::UUID::ZERO,
                    .size = two(from.GetSize()),
                    .pivot = two(from.GetPivot()),
                    .regionOffset = two(from.GetRegionOffset()),
                    .regionSize = two(from.GetRegionSize()),
                    .sortingOrder = from.GetSortingOrder(),
                    .flipX = from.GetFlipX(),
                    .flipY = from.GetFlipY(),
                    .additive = from.GetBlendMode() == Rendering::SpriteBlend::Additive,
                    .circle = circle};
        }

        void AddFromJson(EntityTemplate &with, const EntityObject &from)
        {
            const std::string &object = from.GetGameObject().GetName();
            const nlohmann::json &components = from.GetComponents();
            if (!components.is_object())
            {
                Logger::Error(std::format("EntityObject on '{}': components must be an object with a value for each name", object));
                return;
            }
            for (const auto &[name, value] : components.items())
            {
                const ComponentId type = ComponentTypes::Find(name);
                if (!type.IsValid())
                {
                    Logger::Error(std::format("EntityObject on '{}': there is no entity component {} (is its system's file or "
                                              "native plugin there?)", object, name));
                    continue;
                }
                if (type == IdOf<Position>() || type == IdOf<Rotation>() || type == IdOf<Scale>() || type == IdOf<Parent>())
                {
                    Logger::Error(std::format("EntityObject on '{}': {} comes from the object's transform", object, name));
                    continue;
                }
                const ComponentDesc &desc = ComponentTypes::Get(type);
                const auto there = with.Values().find(type); // a Look or Sprite, from the object's component
                std::vector<std::byte> bytes = there != with.Values().end() ? there->second : desc.defaults;
                bytes.resize(desc.size);
                for (const std::string &wrong : SetFromJson(desc, value, bytes))
                {
                    Logger::Error(std::format("EntityObject on '{}': {}", object, wrong));
                }
                with.With(type, bytes);
            }
        }

        /// The entity of one object, at its place: beside `parent`'s when it has one, else in the world
        EntityTemplate TemplateOf(const GameObject &object, const Entity parent, const Entities &store, const NoteLoss &lost)
        {
            EntityTemplate with;
            const Positionable *const at = object.GetPositionable();
            const Math::Vector3 position = at == nullptr ? Math::Vector3::Zero : parent ? at->GetLocalPosition() : at->GetPosition();
            const Math::Quaternion rotation =
                at == nullptr ? Math::Quaternion::Identity : parent ? at->GetLocalRotation() : at->GetRotation();
            const Math::Vector3 scale = at == nullptr ? Math::Vector3::One : parent ? at->GetLocalScale() : at->GetScale();
            const Position position3{position.x, position.y, position.z};
            const Rotation rotation4{rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()};
            const Scale scale3{scale.x, scale.y, scale.z};
            with.With(position3).With(rotation4).With(scale3);
            if (parent)
            {
                with.With(Parent{parent, position3, rotation4, scale3});
                // Deeper than a scene can nest objects, so it always has a place
                if (const AttachProblem problem = Place(with, store); problem != AttachProblem::None)
                {
                    Logger::Error(std::format("EntityObject: '{}': {}", object.GetName(), ToString(problem)));
                }
            }

            const EntityObject *own = nullptr;
            bool looks = false;
            bool sprite = false;
            for (const auto &component : object.GetAllComponents())
            {
                if (const EntityObject *const found = component->AsEntityObject())
                {
                    own = found;
                    continue;
                }
                if (!component->IsActiveSelf())
                {
                    continue;
                }
                if (const auto *const renderer = dynamic_cast<const Rendering::MeshRenderer *>(component.get()); renderer && !looks)
                {
                    looks = renderer->GetMesh() != nullptr;
                    if (looks)
                    {
                        with.With(LookOf(*renderer, lost));
                    }
                    continue;
                }
                if (const auto *const flat = dynamic_cast<const Rendering::Sprite2D *>(component.get()); flat && !sprite)
                {
                    sprite = true;
                    const Common::Color &color = flat->GetColor();
                    with.With(SpriteOf(*flat, lost)).With(Tint{color.r, color.g, color.b, color.a});
                    continue;
                }
                lost(component->GetTypeName(), object);
            }
            if (own != nullptr && own->IsActiveSelf())
            {
                AddFromJson(with, *own);
            }
            return with;
        }

        /// The first object of the tree with a NetworkObject, or null
        const GameObject *FindNetworked(const std::vector<std::shared_ptr<GameObject>> &tree)
        {
            const auto found = std::ranges::find_if(
                tree, [](const auto &one) { return one->template GetComponent<Network::NetworkObject>() != nullptr; });
            return found != tree.end() ? found->get() : nullptr;
        }

        /// Every object of the tree, parents before their children and children in their order
        std::vector<std::shared_ptr<GameObject>> TreeOf(const std::shared_ptr<GameObject> &root)
        {
            std::vector<std::shared_ptr<GameObject>> all;
            std::vector<std::shared_ptr<GameObject>> next{root};
            while (!next.empty())
            {
                all.push_back(std::move(next.back()));
                next.pop_back();
                const auto children = all.back()->GetChildren();
                next.insert(next.end(), children.rbegin(), children.rend());
            }
            return all;
        }
    }

    EntityPrefab::EntityPrefab(const std::shared_ptr<GameObject> &root, const NoteLoss &lost)
    {
        // Made once, in a store of its own: TemplateOf places what is below by the entity above
        Entities scratch;
        struct Made
        {
            Entity entity;
            std::size_t node = 0;
        };
        std::unordered_map<const GameObject *, Made> made;
        for (const auto &object : TreeOf(root))
        {
            const auto above = object == root ? made.end() : made.find(object->GetParent().get());
            if (object != root && (above == made.end() || !object->IsActiveInHierarchy()))
            {
                continue;
            }
            const bool hasParent = above != made.end();
            EntityTemplate with = TemplateOf(*object, hasParent ? above->second.entity : Entity{}, scratch, lost);
            const std::size_t parent = hasParent ? above->second.node : 0;
            const Entity entity = scratch.Create(with);
            made.emplace(object.get(), Made{entity, _nodes.size()});
            _nodes.push_back({std::move(with), parent});
        }
    }

    std::expected<std::vector<Entity>, AttachProblem> EntityPrefab::Spawn(Entities &store, EntityTemplate root,
                                                                          const std::size_t count) const
    {
        if (const AttachProblem problem = Place(root, store); problem != AttachProblem::None)
        {
            return std::unexpected(problem);
        }
        std::vector<std::vector<Entity>> made(_nodes.size()); // of each node, one a copy
        store.Create(root, count, &made.front());
        for (std::size_t i = 1; i < _nodes.size() && count > 0; ++i)
        {
            const Node &node = _nodes[i];
            const std::vector<Entity> &parents = made[node.parent];
            // Every copy is at the same place, so the first one's is that of all
            EntityTemplate with = node.with;
            Parent link;
            std::memcpy(&link, with.Values().at(IdOf<Parent>()).data(), sizeof(link));
            link.entity = parents.front();
            with.With(link);
            if (const AttachProblem problem = Place(with, store); problem != AttachProblem::None)
            {
                // Too deep, with what the root's own Parent has above it
                for (const std::vector<Entity> &some : made)
                {
                    std::ranges::for_each(some, [&store](const Entity one) { store.Destroy(one); });
                }
                return std::unexpected(problem);
            }
            store.Create(with, count, &made[i]);
            for (std::size_t copy = 1; copy < count; ++copy)
            {
                store.Get<Parent>(made[i][copy])->entity = parents[copy];
            }
        }
        return std::move(made.front());
    }
}

namespace N2Engine
{
    void Scene::ConvertEntityObjects()
    {
        if (!std::exchange(_hasEntityObjects, false) || _editMode)
        {
            return;
        }
        // They are all in the queue still: this runs before anything is taken from it
        std::vector<const GameObject *> chosen; // in the order they joined the scene
        std::unordered_set<const GameObject *> isChosen;
        for (std::size_t i = _attachHead; i < _attachQueue.size(); ++i)
        {
            const Component *const component = _attachQueue[i];
            if (component != nullptr && component->AsEntityObject() != nullptr && component->IsActiveSelf())
            {
                chosen.push_back(&component->GetGameObject());
                isChosen.insert(chosen.back());
            }
        }

        std::vector<std::vector<std::shared_ptr<GameObject>>> trees;
        for (const GameObject *const object : chosen)
        {
            bool isUnderOne = false;
            for (auto up = object->GetParent(); up != nullptr && !isUnderOne; up = up->GetParent())
            {
                isUnderOne = isChosen.contains(up.get());
            }
            if (isUnderOne)
            {
                continue; // it goes with that one
            }
            auto tree = ECS::TreeOf(const_cast<GameObject *>(object)->shared_from_this());
            if (const GameObject *const networked = ECS::FindNetworked(tree))
            {
                Logger::Error(std::format("EntityObject on '{}': '{}' has a NetworkObject, and entities are not replicated: they "
                                          "stay objects (docs/entities.html#objects)", object->GetName(), networked->GetName()));
                continue;
            }
            trees.push_back(std::move(tree));
        }
        if (trees.empty())
        {
            return;
        }

        ECS::Entities &store = GetOrCreateEntities(); // first: it loads the systems' component types
        if (!store.IsOpen())
        {
            Logger::Error(std::format("EntityObject on '{}': a network session makes entities in its ticks only: it stays an "
                                      "object (docs/entities.html#rollback)", trees.front().front()->GetName()));
            return;
        }

        const auto lost = [this](const std::string &what, const GameObject &object) { NoteLostByEntity(what, object); };
        // Before anything attached they are the scene's own, which a network session begins with: those are made a second time,
        // in a store that is kept as a snapshot
        const bool areAuthored = !_hasAttached && !_authoredEntities;
        ECS::Entities authored;
        std::uint32_t group = ECS::Entities::kNoGroup;
        if (areAuthored)
        {
            _authoredGroup = std::make_unique<ECS::EntityGroup>(store);
            group = _authoredGroup->Number();
            (void)authored.NewGroup(); // kAuthoredGroup, the first
        }
        std::vector<std::shared_ptr<GameObject>> gone;
        for (const auto &tree : trees)
        {
            struct Made
            {
                ECS::Entity live;
                ECS::Entity authored;
            };
            std::unordered_map<const GameObject *, Made> entities;
            for (const auto &object : tree)
            {
                // One that is switched off makes no entity, and neither does what is under it
                if (!object->IsActiveInHierarchy())
                {
                    continue;
                }
                const auto parent = object == tree.front() ? entities.end() : entities.find(object->GetParent().get());
                const Made above = parent != entities.end() ? parent->second : Made{};
                ECS::EntityTemplate with = ECS::TemplateOf(*object, above.live, store, lost);
                Made &made = entities[object.get()];
                std::vector<ECS::Entity> created;
                store.Create(with, 1, &created, group);
                if (areAuthored)
                {
                    if (above.authored)
                    {
                        ECS::Parent link;
                        std::memcpy(&link, with.Values().at(ECS::IdOf<ECS::Parent>()).data(), sizeof(link));
                        link.entity = above.authored;
                        with.With(link);
                    }
                    authored.Create(with, 1, &created, kAuthoredGroup);
                    made.authored = created.back();
                }
                made.live = created.front();
            }
            MarkHierarchyForDestruction(tree.front(), gone);
        }
        if (areAuthored)
        {
            _authoredEntities = std::make_unique<ECS::EntitiesSnapshot>();
            authored.Save(*_authoredEntities, Jobs::WorkerPool::Shared());
        }

        // What attached is torn down as ever; what never did has nothing to undo
        for (const auto &object : gone)
        {
            CallOnDestroyForGameObject(object, true);
        }
        ForgetObjects(gone);
        PurgeMarked(gone);
    }

    void Scene::NoteLostByEntity(const std::string &what, const GameObject &object)
    {
        if (_lostByEntities.insert(what).second)
        {
            Logger::Warn(std::format("'{}' became an entity without its {}: an entity takes over the transform, a MeshRenderer, "
                                     "a Sprite2D and what EntityObject lists. Said once for each (docs/entities.html#objects)",
                                     object.GetName(), what));
        }
    }

    std::shared_ptr<const ECS::EntityPrefab> Scene::GetEntityPrefab(const std::string &pathOrUuid, const std::string_view caller)
    {
        (void)GetOrCreateEntities(); // it loads the systems' component types
        const IO::AssetMetadata meta = PrefabSpawn::Resolve(pathOrUuid, caller);
        // A file that was loaded again is another asset, and types can change with a hot reload
        const auto file = IO::ResourceLoader::Instance().LoadByUUID<PrefabFile>(meta.uuid);
        const std::uint64_t types = ECS::ComponentTypes::Redefinitions();
        auto at = std::ranges::find(_entityPrefabs, meta.uuid, &KeptPrefab::uuid);
        if (at == _entityPrefabs.end())
        {
            at = _entityPrefabs.insert(at, KeptPrefab{.uuid = meta.uuid});
        }
        KeptPrefab &kept = *at;
        if (kept.prefab == nullptr || kept.file != file || kept.types != types)
        {
            kept.prefab = nullptr; // should the new one fail
            const std::shared_ptr<GameObject> root = PrefabSpawn::Build(meta, caller);
            if (ECS::FindNetworked(ECS::TreeOf(root)) != nullptr)
            {
                throw std::runtime_error(std::format("{}: prefab '{}' has a NetworkObject, and entities are not replicated", caller,
                                                     meta.resourcePath.ToString()));
            }
            if (!root->IsActiveInHierarchy())
            {
                throw std::runtime_error(std::format("{}: prefab '{}' is switched off, so it makes no entity", caller,
                                                     meta.resourcePath.ToString()));
            }
            kept.prefab = std::make_shared<const ECS::EntityPrefab>(
                root, [this](const std::string &what, const GameObject &object) { NoteLostByEntity(what, object); });
            kept.file = file;
            kept.types = types;
        }
        return kept.prefab;
    }

    std::size_t Scene::CountAuthoredEntities() const
    {
        return _authoredGroup ? _authoredGroup->Count() : 0;
    }

    void Scene::MakeAuthoredEntities()
    {
        if (!_authoredEntities || !_entities || _entities->HasGroup(kAuthoredGroup))
        {
            return;
        }
        if (const auto made = _entities->Restore(*_authoredEntities, true, Jobs::WorkerPool::Shared()); !made)
        {
            Logger::Error(std::format("The entities of scene '{}' could not be made: {}", sceneName, made.error()));
        }
    }

    void Scene::ForgetObjects(const std::vector<std::shared_ptr<GameObject>> &objects) const
    {
        std::unordered_set<const GameObject *> goneObjects;
        std::unordered_set<const Component *> goneComponents;
        for (const auto &object : objects)
        {
            goneObjects.insert(object.get());
            for (const auto &component : object->GetAllComponents())
            {
                goneComponents.insert(component.get());
            }
        }
        const std::function<bool(const GameObject *)> isObject = [&](const GameObject *one) { return goneObjects.contains(one); };
        const std::function<bool(const Component *)> isComponent = [&](const Component *one) { return goneComponents.contains(one); };
        TraverseAll([&](const std::shared_ptr<GameObject> &object)
        {
            if (goneObjects.contains(object.get()))
            {
                return;
            }
            for (const auto &component : object->GetAllComponents())
            {
                component->ForgetGameObjectsIf(isObject);
                component->ForgetComponentsIf(isComponent);
            }
        });
    }
}

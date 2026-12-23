#include "engine/network/SessionEntities.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/NetworkWorld.hpp"
#include "engine/sceneManagement/Scene.hpp"

namespace N2Engine::Network
{
    namespace
    {
        using Owner = EntitiesState::Owner;

        struct Place
        {
            Owner owner; // without its group
            bool parked = false;
        };

        Place PlaceOf(const NetworkWorld &world, const ECS::EntitySource &source)
        {
            const Component &component = source.SourceComponent();
            GameObject &object = component.GetGameObject();
            Place place;
            const auto &components = object.GetAllComponents();
            const auto at = std::ranges::find_if(components, [&](const auto &other) { return other.get() == &component; });
            place.owner.component = static_cast<std::uint32_t>(at - components.begin());
            for (GameObject *up = &object; up != nullptr; up = up->GetParent().get())
            {
                const NetworkObject *const net = up->GetComponent<NetworkObject>();
                if (net == nullptr || !net->GetNetworkId().IsValid())
                {
                    continue;
                }
                place.owner.netId = net->GetNetworkId().value;
                const NetworkWorld::ParkedObject *const parked = world.FindParked(net->GetNetworkId());
                place.parked = parked != nullptr && parked->object == net;
                if (up != &object)
                {
                    const std::vector<GameObject::Ptr> below = up->GetChildrenRecursive();
                    const auto node = std::ranges::find_if(below, [&](const auto &child) { return child.get() == &object; });
                    place.owner.node = static_cast<std::uint32_t>(node - below.begin()) + 1;
                }
                return place;
            }
            place.owner.object = object.GetUUID().ToString();
            return place;
        }

        /// Without the group: what is the same on every machine, and in every run
        auto Key(const Owner &owner)
        {
            return std::tie(owner.netId, owner.node, owner.object, owner.component);
        }

        ECS::Entities *StoreOf(const NetworkWorld &world)
        {
            const Scene *const scene = world.GetScene();
            return scene != nullptr ? scene->GetEntities() : nullptr;
        }
    }

    void SaveEntities(const NetworkWorld &world, EntitiesState &out)
    {
        out.owners.clear();
        const ECS::Entities *const store = StoreOf(world);
        out.present = store != nullptr;
        if (store == nullptr)
        {
            out.store = {};
            return;
        }
        store->Save(out.store, Jobs::WorkerPool::Shared());
        for (ECS::EntitySource *const source : store->Sources())
        {
            if (const ECS::EntityGroup &group = source->SourceGroup(); group.Store() == store)
            {
                Owner &owner = out.owners.emplace_back(PlaceOf(world, *source).owner);
                owner.group = group.Number();
            }
        }
    }

    std::expected<void, std::string> RestoreEntities(const NetworkWorld &world, const EntitiesState &from)
    {
        ECS::Entities *const store = StoreOf(world);
        if (!from.present)
        {
            if (store != nullptr)
            {
                store->StartOver();
            }
            return {};
        }
        if (store == nullptr)
        {
            return std::unexpected(std::string("the snapshot has entities and this scene has no entity store"));
        }
        return store->Restore(from.store, false, Jobs::WorkerPool::Shared());
    }

    std::expected<void, std::string> JoinEntities(const NetworkWorld &world, const EntitiesState &from)
    {
        Scene *const scene = world.GetScene();
        if (scene == nullptr)
        {
            return {};
        }
        ECS::Entities &store = scene->GetOrCreateEntities();
        if (!from.present)
        {
            store.StartOver();
        }
        else if (auto restored = store.Restore(from.store, true, Jobs::WorkerPool::Shared()); !restored)
        {
            return restored;
        }

        std::map<std::tuple<std::uint32_t, std::uint32_t, std::string, std::uint32_t>, std::uint32_t> groups;
        for (const Owner &owner : from.owners)
        {
            if (owner.group == ECS::Entities::kNoGroup || owner.group >= from.store.groups.size() ||
                from.store.groups[owner.group].serial == 0)
            {
                return std::unexpected(std::string("the snapshot's entities are damaged: an owner's group is not there"));
            }
            groups.emplace(Key(owner), owner.group);
        }
        const std::vector<ECS::EntitySource *> sources = store.Sources(); // a copy: some are removed
        for (ECS::EntitySource *const source : sources)
        {
            const Place place = PlaceOf(world, *source);
            if (const auto found = groups.find(Key(place.owner)); found != groups.end())
            {
                source->SourceGroup().TakeOver(store, found->second);
                groups.erase(found);
            }
            else if (!place.parked)
            {
                // Its object is gone on the other machines, or never was there: entities of its own would differ from theirs
                Logger::Warn(std::format("'{}' has entities of its own here and not on the machines of the session: it gets none "
                                         "(docs/entities.html#rollback)",
                                         source->SourceComponent().GetGameObject().GetName()));
                store.RemoveSource(*source);
            }
        }
        if (!groups.empty())
        {
            Logger::Warn(std::format("The session has {} group(s) of entities whose component is not in this scene: they are "
                                     "simulated and not drawn. Spawn the objects through the network session, or have them in "
                                     "the scene (docs/entities.html#rollback)",
                                     groups.size()));
        }
        return {};
    }

    SessionEntities::SessionEntities(const NetworkWorld &world) : _world(world)
    {
        Scene *const scene = world.GetScene();
        if (scene == nullptr)
        {
            return;
        }
        // A session can begin before the scene's first pass over its components: its own entities are made first, as ever
        scene->ConvertEntityObjects();
        // Made here if need be, so what makes it later finds it with the session's rules
        _store = &scene->GetOrCreateEntities();
        _lifetime = _store->Lifetime();
        std::size_t owned = scene->CountAuthoredEntities(); // they come back in the first tick
        for (ECS::EntitySource *const source : _store->Sources())
        {
            owned += source->SourceGroup().Count();
        }
        if (_store->Count() > owned)
        {
            Logger::Warn(std::format("{} entities made before the network session are gone: a session begins with none. Make them "
                                     "in its first tick (docs/entities.html#rollback)",
                                     _store->Count() - owned));
        }
        _store->StartOver();
        _store->SetStartsSources(true);
        _store->SetOpen(false);
    }

    SessionEntities::~SessionEntities()
    {
        if (ECS::Entities *const store = Store())
        {
            store->SetStartsSources(false);
            store->SetOpen(true);
        }
    }

    SessionEntities::Tick::Tick(SessionEntities &session) : _session(session)
    {
        if (ECS::Entities *const store = session.Store())
        {
            store->SetOpen(true);
            session._world.GetScene()->MakeAuthoredEntities();
        }
    }

    SessionEntities::Tick::~Tick()
    {
        if (ECS::Entities *const store = _session.Store())
        {
            store->SetOpen(false);
        }
    }

    void SessionEntities::Tick::End()
    {
        ECS::Entities *const store = _session.Store();
        if (store == nullptr)
        {
            return;
        }
        // Sorted: they are in the order they attached, and a respawn out of the pool attaches nothing
        std::vector<std::pair<Owner, ECS::EntitySource *>> ending;
        std::vector<std::pair<Owner, ECS::EntitySource *>> starting;
        for (ECS::EntitySource *const source : store->Sources())
        {
            Place place = PlaceOf(_session._world, *source);
            const bool has = source->SourceGroup().Store() == store;
            if (has == place.parked)
            {
                (has ? ending : starting).emplace_back(std::move(place.owner), source);
            }
        }
        for (auto *const list : {&ending, &starting})
        {
            std::ranges::sort(*list, [](const auto &a, const auto &b) { return Key(a.first) < Key(b.first); });
        }
        for (const auto &[owner, source] : ending)
        {
            store->DestroyGroup(source->SourceGroup().Number());
        }
        for (const auto &[owner, source] : starting)
        {
            source->StartEntities();
        }

        for (std::string &found : store->FrameWritesOfTickState())
        {
            if (std::ranges::count(_session._warned, found) == 0)
            {
                Logger::Warn(std::format("Network session: {}. Its value then depends on each machine's frame rate and the "
                                         "session ends as a desync: write it in a fixed system (docs/entities.html#rollback)",
                                         found));
                _session._warned.push_back(std::move(found));
            }
        }
    }
}

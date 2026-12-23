#include "engine/network/StateHash.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <format>
#include <map>
#include <string>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/NetworkWorld.hpp"
#include "engine/network/ReplicationLayout.hpp"
#include "engine/physics/IPhysicsBackend.hpp"
#include "engine/physics2d/Physics2DWorld.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginState.hpp"
#include "engine/sceneManagement/Scene.hpp"

namespace N2Engine::Network
{
    // The plugin leaves' ids stay clear of the physics leaves, however many plugins there are: StatefulPlugins keeps at
    // most MaxStatePlugins of them
    static_assert(static_cast<std::size_t>(kPluginFieldId) + Plugins::PluginRegistry::MaxStatePlugins <= kEntitiesFieldId);

    namespace
    {
        /// The error each plugin's hash callback last failed with, as logged: a failing hash is logged once, not on every
        /// tree build (every checkpoint and every resimulation reaching it), and again only after a hash that worked or
        /// with another message. Keyed by the plugin, which outlives a session; main thread only, as every call into a
        /// plugin.
        std::map<const Plugins::Plugin *, std::string> g_loggedHashErrors;
        /// The same for component types' instance hashes: one line per type, not per instance
        std::map<const Plugins::PluginComponentType *, std::string> g_loggedInstanceHashErrors;

        /// The plugin components on `root` whose instance state the hash covers, in component order
        void InstanceComponents(const GameObject &root, std::vector<Plugins::PluginComponent *> &out)
        {
            out.clear();
            for (const std::unique_ptr<Component> &component : root.GetAllComponents())
            {
                auto *const plugin = dynamic_cast<Plugins::PluginComponent *>(component.get());
                if (plugin != nullptr && plugin->GetType() != nullptr && plugin->GetType()->HasInstanceState())
                {
                    out.push_back(plugin);
                }
            }
        }
    }

    std::optional<N2Net::HashTree> BuildStateHashTree(const NetworkWorld &world, LayoutCache &layouts, const std::uint32_t tick)
    {
        return BuildStateHashTree(world, layouts, tick, nullptr);
    }

    std::optional<N2Net::HashTree> BuildStateHashTree(const NetworkWorld &world, LayoutCache &layouts, const std::uint32_t tick,
                                                      const Physics::IPhysicsBackend *const physics)
    {
        const std::vector<const Plugins::Plugin *> loaded = Plugins::PluginRegistry::Instance().Loaded();
        return BuildStateHashTree(world, layouts, tick, physics, loaded);
    }

    std::optional<N2Net::HashTree> BuildStateHashTree(const NetworkWorld &world, LayoutCache &layouts, const std::uint32_t tick,
                                                      const Physics::IPhysicsBackend *const physics,
                                                      const std::span<const Plugins::Plugin *const> given)
    {
        // Whatever list the caller has (RollbackWorld::StatePlugins is already this): only those with callbacks, in name
        // order, one per name, at most MaxStatePlugins, so every peer gives each plugin the same leaf
        const std::vector<const Plugins::Plugin *> plugins = Plugins::StatefulPlugins(given);
        const bool instances = Plugins::PluginRegistry::Instance().HasComponentState();
        std::vector<Plugins::PluginComponent *> stateful;
        std::vector<std::byte> scratch;
        N2Net::HashTreeBuilder builder(tick);
        const WorldReferences references(world);

        const auto leaf = [](const std::uint64_t hash)
        {
            std::array<std::uint8_t, 8> bytes{};
            for (std::size_t i = 0; i < bytes.size(); ++i)
            {
                bytes[i] = static_cast<std::uint8_t>((hash >> (8 * i)) & 0xFFu);
            }
            return bytes;
        };
        std::optional<std::uint64_t> physicsHash;
        if (physics != nullptr)
        {
            physicsHash = physics->HashSimulatedState();
        }
        // The scene's 2D world (Box2D) is in the hash whenever it exists, whatever the session mode
        std::optional<std::uint64_t> physics2DHash;
        std::optional<std::uint64_t> entitiesHash;
        if (const Scene *const scene = world.GetScene(); scene != nullptr)
        {
            if (const Physics2D::Physics2DWorld *const world2D = scene->GetPhysics2DWorld(); world2D != nullptr)
            {
                physics2DHash = world2D->HashSimulatedState();
            }
            if (const ECS::Entities *const entities = scene->GetEntities(); entities != nullptr)
            {
                entitiesHash = entities->HashSimulatedState(Jobs::WorkerPool::Shared());
            }
        }
        if (physicsHash.has_value() || physics2DHash.has_value() || entitiesHash.has_value() || !plugins.empty())
        {
            if (!builder.AddObject(kPhysicsObjectId))
            {
                return std::nullopt;
            }
            if (physicsHash.has_value() && !builder.AddField(kPhysicsObjectId, kPhysicsFieldId, leaf(*physicsHash)))
            {
                return std::nullopt;
            }
            if (physics2DHash.has_value() && !builder.AddField(kPhysicsObjectId, kPhysics2DFieldId, leaf(*physics2DHash)))
            {
                return std::nullopt;
            }
            if (entitiesHash.has_value() && !builder.AddField(kPhysicsObjectId, kEntitiesFieldId, leaf(*entitiesHash)))
            {
                return std::nullopt;
            }
            for (std::size_t i = 0; i < plugins.size(); ++i)
            {
                const Plugins::Plugin &plugin = *plugins[i];
                // The version too: players who start together with different ones differ at the first checkpoint
                std::vector<std::uint8_t> bytes(plugin.name.begin(), plugin.name.end());
                bytes.push_back(0);
                bytes.insert(bytes.end(), plugin.version.begin(), plugin.version.end());
                bytes.push_back(0);
                if (const auto hash = Plugins::HashState(plugin); hash.has_value())
                {
                    const auto encoded = leaf(*hash);
                    bytes.insert(bytes.end(), encoded.begin(), encoded.end());
                    g_loggedHashErrors.erase(&plugin);
                }
                else if (const auto logged = g_loggedHashErrors.find(&plugin);
                         logged == g_loggedHashErrors.end() || logged->second != hash.error())
                {
                    Logger::Error(std::format("State hash of tick {}: {}", tick, hash.error()));
                    g_loggedHashErrors[&plugin] = hash.error();
                }
                if (!builder.AddField(kPhysicsObjectId, static_cast<std::uint16_t>(kPluginFieldId + i), bytes))
                {
                    return std::nullopt;
                }
            }
        }

        for (const auto &entry : world.Objects())
        {
            NetworkObject *const networkObject = entry.second;
            if (networkObject == nullptr)
            {
                continue;
            }
            const std::uint32_t id = entry.first;
            GameObject &gameObject = networkObject->GetGameObject();
            const ObjectLayout &layout = layouts.Get(NetworkId{id}, gameObject);

            if (!builder.AddObject(id))
            {
                return std::nullopt;
            }

            const std::array<std::uint8_t, 2> layoutBytes = {static_cast<std::uint8_t>(layout.hash & 0xFFu),
                                                             static_cast<std::uint8_t>(layout.hash >> 8)};
            const ClientId owner = networkObject->GetOwner();
            const std::array<std::uint8_t, 5> meta = {
                static_cast<std::uint8_t>(owner & 0xFFu), static_cast<std::uint8_t>((owner >> 8) & 0xFFu),
                static_cast<std::uint8_t>((owner >> 16) & 0xFFu), static_cast<std::uint8_t>((owner >> 24) & 0xFFu),
                static_cast<std::uint8_t>(networkObject->IsSpawned() ? 1 : 0)};
            if (!builder.AddField(id, kLayoutFieldId, layoutBytes) || !builder.AddField(id, kMetaFieldId, meta))
            {
                return std::nullopt;
            }

            if (instances)
            {
                InstanceComponents(gameObject, stateful);
                std::vector<std::uint8_t> bytes;
                for (std::size_t k = 0; k < stateful.size(); ++k)
                {
                    Plugins::PluginComponent &component = *stateful[k];
                    const std::string &name = component.GetType()->typeName;
                    bytes.insert(bytes.end(), name.begin(), name.end());
                    bytes.push_back(0);
                    if (component.GetInstance() == nullptr)
                    {
                        bytes.push_back(0);
                    }
                    else
                    {
                        bytes.push_back(1);
                        const Plugins::PluginComponentType *const type = component.GetType();
                        if (const auto hash = Plugins::HashInstanceState(*type, component.GetInstance(), scratch);
                            hash.has_value())
                        {
                            const auto encoded = leaf(*hash);
                            bytes.insert(bytes.end(), encoded.begin(), encoded.end());
                            g_loggedInstanceHashErrors.erase(type);
                        }
                        else if (const auto logged = g_loggedInstanceHashErrors.find(type);
                                 logged == g_loggedInstanceHashErrors.end() || logged->second != hash.error())
                        {
                            Logger::Error(std::format("State hash of tick {}: net object {}: {}", tick, id, hash.error()));
                            g_loggedInstanceHashErrors[type] = hash.error();
                        }
                    }
                    // The last leaf takes the components past the leaves there are
                    if (k + 1 < kMaxInstanceStateLeaves || k + 1 == stateful.size())
                    {
                        const std::size_t place = std::min(k, kMaxInstanceStateLeaves - 1);
                        if (!builder.AddField(id, static_cast<std::uint16_t>(kInstanceStateFieldId + place), bytes))
                        {
                            return std::nullopt;
                        }
                        bytes.clear();
                    }
                }
            }

            if (!layout.usable)
            {
                continue;
            }
            const ObjectState state = EncodeObjectState(layout, gameObject, &references);
            for (std::size_t i = 0; i < state.fields.size(); ++i)
            {
                if (!builder.AddField(id, static_cast<std::uint16_t>(i), state.fields[i]))
                {
                    return std::nullopt;
                }
            }
        }
        return builder.Build();
    }

    std::string DescribeHashedField(const NetworkWorld &world, LayoutCache &layouts, const std::uint32_t objectId,
                                    const std::uint16_t fieldId)
    {
        const std::vector<const Plugins::Plugin *> loaded = Plugins::PluginRegistry::Instance().Loaded();
        return DescribeHashedField(world, layouts, objectId, fieldId, loaded);
    }

    std::string DescribeHashedField(const NetworkWorld &world, LayoutCache &layouts, const std::uint32_t objectId,
                                    const std::uint16_t fieldId,
                                    const std::span<const Plugins::Plugin *const> given)
    {
        if (objectId == kPhysicsObjectId && fieldId >= kPluginFieldId && fieldId < kEntitiesFieldId)
        {
            // Normalised as BuildStateHashTree does, so the place names the same plugin
            const std::vector<const Plugins::Plugin *> plugins = Plugins::StatefulPlugins(given);
            if (static_cast<std::size_t>(fieldId - kPluginFieldId) < plugins.size())
            {
                return "<plugin " + plugins[fieldId - kPluginFieldId]->name + ">";
            }
        }
        if (objectId == kPhysicsObjectId && fieldId == kPhysicsFieldId)
        {
            return "<physics>";
        }
        if (objectId != kPhysicsObjectId && fieldId >= kInstanceStateFieldId &&
            fieldId < kInstanceStateFieldId + kMaxInstanceStateLeaves)
        {
            NetworkObject *const networkObject = world.Find(NetworkId{objectId});
            if (networkObject == nullptr)
            {
                return {};
            }
            std::vector<Plugins::PluginComponent *> stateful;
            InstanceComponents(networkObject->GetGameObject(), stateful);
            const std::size_t place = fieldId - kInstanceStateFieldId;
            if (place >= stateful.size())
            {
                return {};
            }
            std::string name = "<instance " + stateful[place]->GetType()->typeName;
            if (place + 1 == kMaxInstanceStateLeaves && stateful.size() > kMaxInstanceStateLeaves)
            {
                name += std::format(" and {} more", stateful.size() - kMaxInstanceStateLeaves);
            }
            return name + ">";
        }
        if (objectId == kPhysicsObjectId && fieldId == kPhysics2DFieldId)
        {
            return "<physics2d>";
        }
        if (objectId == kPhysicsObjectId && fieldId == kEntitiesFieldId)
        {
            return "<entities>";
        }
        NetworkObject *const networkObject = world.Find(NetworkId{objectId});
        if (networkObject == nullptr)
        {
            return {};
        }
        if (fieldId == kLayoutFieldId)
        {
            return "<layout>";
        }
        if (fieldId == kMetaFieldId)
        {
            return "<meta>";
        }
        GameObject &gameObject = networkObject->GetGameObject();
        const ObjectLayout &layout = layouts.Get(NetworkId{objectId}, gameObject);
        if (fieldId >= layout.fields.size())
        {
            return {};
        }
        std::string name;
        const auto &components = gameObject.GetAllComponents();
        const std::size_t componentSlot = layout.fieldComponent[fieldId];
        if (componentSlot < layout.components.size())
        {
            const std::size_t index = layout.components[componentSlot].index;
            if (index < components.size() && components[index] != nullptr)
            {
                name = components[index]->GetTypeName() + ".";
            }
        }
        return name + layout.fields[fieldId].name;
    }
}

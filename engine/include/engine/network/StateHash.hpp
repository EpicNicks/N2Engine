#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "engine/network/NetworkId.hpp"
#include "engine/network/n2net/HashTree.hpp"

namespace N2Engine::Physics
{
    class IPhysicsBackend;
}

namespace N2Engine::Plugins
{
    struct Plugin;
}

namespace N2Engine::Network
{
    class LayoutCache;
    class NetworkWorld;

    /**
     * Builds the lockstep state-hash tree (netcode C3, design 4.5) from the REAL replicated fields of a NetworkWorld.
     *
     * Shape: tick -> one object per registered NetworkObject (object id = net id) -> one leaf per replicated field.
     * A field's leaf is HashTree::LeafHash over the bytes EncodeObjectState produces for it, the very codec the
     * replication wire uses, so a quantised field (Range u16, replicationStep, smallest-three quaternion, 8-bit colour)
     * is hashed in its ENCODED form: two values that encode alike hash alike, and a change smaller than the quantum is
     * not a difference. Field id = the field's index in ObjectLayout::fields, which is the one order both peers derive
     * from the same components. Walking is by ascending net id (NetworkWorld::Objects is an ordered map) and the builder
     * sorts anyway, so no hash-map iteration order reaches the result.
     *
     * Two bookkeeping leaves per object are added, ids that no field index reaches (at most 64 fields):
     *   kLayoutFieldId  the 16-bit layout hash (components and every field's wire format): peers with different layouts
     *                   differ here instead of silently hashing different things alike
     *   kMetaFieldId    owner client id (u32 LE) and a spawned flag (u8)
     * A field that could not be read or encoded this time (empty bytes) still gets a leaf, over zero bytes, so
     * "unreadable" is state too. An object with no replicated fields is just its two bookkeeping leaves.
     *
     * Native plugins with state callbacks (Plugins::HashState) add one leaf each on kPhysicsObjectId, after the physics
     * leaves; a session without such a plugin has none, and its tree is what it would be without plugins. Each plugin
     * component with instance state callbacks on a net object's root adds a leaf to its object,
     * kInstanceStateFieldId + its place among them (docs/netcode.html#component-state).
     *
     * Not covered: anything not marked Replicated (local fields, unreplicated physics state), objects without a
     * NetworkObject, and the state of a plugin without state callbacks.
     */
    inline constexpr std::uint16_t kLayoutFieldId = 0xFFFF;
    inline constexpr std::uint16_t kMetaFieldId = 0xFFFE;
    /// The physics leaf (netcode C5): IPhysicsBackend::HashSimulatedState as a u64 LE, on object kPhysicsObjectId, which
    /// no net id is (net ids start at 1). It covers the bodies in the simulation, networked or not, and skips parked ones.
    inline constexpr std::uint16_t kPhysicsFieldId = 0xFFFD;
    inline constexpr std::uint32_t kPhysicsObjectId = 0;
    /// The 2D physics leaf: Physics2DWorld::HashSimulatedState of the scene's 2D world (Box2D), also on kPhysicsObjectId.
    /// Present whenever the scene has a 2D world, in lockstep and rollback alike.
    inline constexpr std::uint16_t kPhysics2DFieldId = 0xFFFC;
    /// The leaf of the scene's entities (docs/entities.html#rollback): ECS::Entities::HashSimulatedState as a u64 LE, also on
    /// kPhysicsObjectId. None for a scene that has had no entities.
    inline constexpr std::uint16_t kEntitiesFieldId = 0xFFFB;
    /// The native plugins' leaves, on kPhysicsObjectId: the i-th plugin by name with state callbacks has field
    /// kPluginFieldId + i, over its name, a zero byte, its version, a zero byte and its hash as a u64 LE (no hash when
    /// its callback failed, which is logged: a peer whose hash worked then differs)
    inline constexpr std::uint16_t kPluginFieldId = 0xFF00;
    /// The instance state leaves of one object: the k-th plugin component on the root with instance state callbacks has
    /// field kInstanceStateFieldId + k, over its type name, a zero byte, 1 and its hash as a u64 LE (0 and no hash when it
    /// has no instance; 1 and no hash when the hash failed, which is logged). The components past kMaxInstanceStateLeaves
    /// - 1 share the last leaf, their bytes one after another.
    inline constexpr std::uint16_t kInstanceStateFieldId = 0xFE00;
    inline constexpr std::size_t kMaxInstanceStateLeaves = 128;

    /// nullopt when a HashTree bound is exceeded (more than kMaxTreeObjects objects or kMaxFieldsPerObject leaves)
    [[nodiscard]] std::optional<N2Net::HashTree> BuildStateHashTree(const NetworkWorld &world, LayoutCache &layouts,
                                                                    std::uint32_t tick);

    /// The same tree plus the physics leaf when `physics` is not null and has a HashSimulatedState (what the rollback
    /// runtime exchanges: a rollback peer and a lockstep peer hash the same confirmed state alike, parked bodies or not).
    /// This form and the one above take the plugins with state callbacks that are loaded in the process.
    [[nodiscard]] std::optional<N2Net::HashTree> BuildStateHashTree(const NetworkWorld &world, LayoutCache &layouts,
                                                                    std::uint32_t tick,
                                                                    const Physics::IPhysicsBackend *physics);

    /// The same with the plugins given (RollbackWorld::StatePlugins). Any list will do: only those with state callbacks
    /// count, ordered by name, one per name, at most PluginRegistry::MaxStatePlugins (Plugins::StatefulPlugins), so the
    /// leaves are the same on every peer and never reach the physics leaves' ids.
    [[nodiscard]] std::optional<N2Net::HashTree> BuildStateHashTree(const NetworkWorld &world, LayoutCache &layouts,
                                                                    std::uint32_t tick,
                                                                    const Physics::IPhysicsBackend *physics,
                                                                    std::span<const Plugins::Plugin *const> plugins);

    /// A readable name for a leaf the bisection reported: "Component.field" for a field index, "<layout>", "<meta>",
    /// "<physics>", "<physics2d>", "<plugin name>" (the plugin at that place in Plugins::LoadedStatefulPlugins) or
    /// "<instance plugin.Component>" for an instance state leaf.
    /// Empty when the object or field is not in the world now.
    [[nodiscard]] std::string DescribeHashedField(const NetworkWorld &world, LayoutCache &layouts, std::uint32_t objectId,
                                                  std::uint16_t fieldId);

    /// The same with the plugins the tree was built with, normalised as BuildStateHashTree does
    [[nodiscard]] std::string DescribeHashedField(const NetworkWorld &world, LayoutCache &layouts, std::uint32_t objectId,
                                                  std::uint16_t fieldId,
                                                  std::span<const Plugins::Plugin *const> plugins);
}

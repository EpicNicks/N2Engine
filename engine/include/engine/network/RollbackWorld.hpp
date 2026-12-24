#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <math/DeterministicRandom.hpp>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "engine/Transform.hpp"
#include "engine/physics/BodyState.hpp"
#include "engine/physics/PhysicsHandle.hpp"

#include "engine/network/NetworkId.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/NetworkWorld.hpp"
#include "engine/network/SessionEntities.hpp"
#include "engine/network/ReplicationLayout.hpp"

namespace N2Engine::Physics
{
    class IPhysicsBackend;
}

namespace N2Engine::Plugins
{
    struct Plugin;
    struct PluginComponentType;
    class PluginComponent;
}

namespace N2Engine::Network
{
    /**
     * One saved simulation state (netcode C5, design 4.4): the part of the world a rollback puts back. Made by
     * RollbackWorld::Save, applied by RollbackWorld::Restore. It belongs to the process and the build that made it (the
     * physics part is the backend's own bytes), it is not a wire format.
     */
    struct WorldSnapshot
    {
        struct Object
        {
            std::uint32_t id = 0;
            ClientId owner = kServerClientId;
            bool spawned = false;
            std::string prefab;
            /// The GameObject's own active flag (it decides whether a Rigidbody's body is in the simulation)
            bool active = true;
            /// Every replicated field, unquantised
            ObjectValues values;
            /// The body of a Rigidbody on the root, as GetBodyState read it (nullopt: none, or not in the simulation).
            /// Restore does not use it (the physics part is exact); a late joiner whose backend refuses the physics part
            /// puts the bodies back from it (RestoreForJoin)
            std::optional<Physics::BodyState> body;

            /// One Rigidbody's body in the object's hierarchy: `node` 0 is the root, node k the (k-1)th object of
            /// GetChildrenRecursive
            struct BodyHandle
            {
                std::uint32_t node = 0;
                Physics::PhysicsBodyHandle handle;

                friend bool operator==(const BodyHandle &, const BodyHandle &) = default;
            };
            /// The handles of the Rigidbodies' bodies on the root and its descendants (only those that have a body). A
            /// late joiner instantiates the object's prefab and has the backend create these bodies under the same
            /// handles (IPhysicsBackend::ClaimBodyHandles), so its bodies are the snapshot's and the physics part applies
            /// exactly (RestoreForJoin)
            std::vector<BodyHandle> bodyHandles;

            /// One 2D body (Box2D) in the object's hierarchy: `node` as for BodyHandle. A node has one entry per body it
            /// owns, in order: its Rigidbody2D's, then each Collider2D's own body (a collider without a Rigidbody2D makes a
            /// static one); a collider on a Rigidbody2D's object shares that body and adds none.
            struct Body2D
            {
                std::uint32_t node = 0;
                Physics::PhysicsBodyHandle handle;
                /// The node's world pose and the body's velocities when saved: what a joiner whose build cannot take the
                /// Box2D image puts back instead (RestoreForJoin, exactPhysics2d false)
                Math::Vector3 position;
                Math::Quaternion rotation;
                float linearVelocityX = 0.0f;
                float linearVelocityY = 0.0f;
                float angularVelocity = 0.0f;

                friend bool operator==(const Body2D &, const Body2D &) = default;
            };
            /// The 2D bodies of the root and its descendants, when the scene has a 2D world. A late joiner gives each of
            /// its own bodies of the same node the handle saved here (Physics2DWorld::RestoreStateForJoin), so the 2D part
            /// applies to the right bodies even when the two peers made them in another order
            std::vector<Body2D> bodies2d;

            /// The own state of one native plugin component's instance (docs/netcode.html#component-state): its bytes are
            /// WorldSnapshot::instanceBytes[offset, offset + size)
            struct InstanceState
            {
                /// The component's position in the root's GetAllComponents()
                std::uint32_t component = 0;
                std::uint32_t offset = 0;
                std::uint32_t size = 0;

                friend bool operator==(const InstanceState &, const InstanceState &) = default;
            };
            /// One per plugin component on the root whose type has instance state callbacks and whose instance exists, in
            /// component order (format 5)
            std::vector<InstanceState> instanceStates;
        };

        /// The state BEFORE tick `tick` runs (so the world after tick - 1 ticks)
        std::uint32_t tick = 0;
        /// NetworkWorld::NextId at save time
        std::uint32_t nextId = 0;
        /// The live net objects, ascending by id
        std::vector<Object> objects;

        /// An object parked when the snapshot was saved (despawned and not released yet, or a spawn a rollback undid): out
        /// of the simulation, but its bodies are still in the physics worlds, disabled. Restore does not use this list (it
        /// parks and unparks by itself); a late joiner makes and parks these objects too (RestoreForJoin), so its physics
        /// worlds hold the same bodies, and Box2D's id pools then agree with the other peer's
        struct Parked
        {
            std::uint32_t id = 0;
            ClientId owner = kServerClientId;
            bool spawned = false;
            std::string prefab;
            NetworkWorld::ParkReason reason = NetworkWorld::ParkReason::Despawned;
            /// The tick it was parked at
            std::uint32_t tick = 0;
            std::vector<Object::BodyHandle> bodyHandles;
            std::vector<Object::Body2D> bodies2d;
        };
        /// Ascending by id; no id of `objects` is in it
        std::vector<Parked> parked;
        /// IPhysicsBackend::SaveState bytes; empty when the world has no snapshot-capable backend
        std::vector<std::byte> physics;
        bool hasPhysics = false;
        /// Physics2DWorld::SaveState bytes of the scene's 2D world (Box2D); hasPhysics2d is false when the scene had none.
        /// SerializeWorldSnapshot carries it (format 3), so a late joiner or spectator of a scene with a 2D world starts
        /// from it (RestoreForJoin)
        std::vector<std::byte> physics2d;
        bool hasPhysics2d = false;
        /// The global seeded RNG stream (math/Random.hpp); nullopt when it was not seeded
        std::optional<std::uint32_t> rng;
        /// The registered DeterministicRandom streams (RollbackWorld::AddRandomStream), in registration order
        std::vector<std::uint32_t> streams;

        /// The simulation state of one native plugin with state callbacks (docs/netcode.html#plugin-state)
        struct PluginState
        {
            std::string name;
            std::string version;
            /// What the plugin's save callback wrote
            std::vector<std::byte> bytes;

            friend bool operator==(const PluginState &, const PluginState &) = default;
        };
        /// Ascending by name, one per plugin of RollbackWorld::StatePlugins (format 4)
        std::vector<PluginState> plugins;

        /// The bytes of every Object::InstanceState, one after another in object and component order: one buffer, so a
        /// ring slot reuses its capacity and a save allocates nothing per instance (format 5)
        std::vector<std::byte> instanceBytes;

        /// The scene's entities (docs/entities.html#rollback, format 6)
        EntitiesState entities;

        /// The bytes of one instance state
        [[nodiscard]] std::span<const std::byte> InstanceBytes(const Object::InstanceState &state) const
        {
            return std::span<const std::byte>(instanceBytes).subspan(state.offset, state.size);
        }
    };

    /// The bytes of a snapshot that travel to a late joiner or a spectator (netcode C6): "N2WS", a format version (2: the
    /// body handles were added; 3: the 2D part, each object's 2D bodies and the parked objects; 4: the native plugins'
    /// state; 5: the plugin components' instance states; 6: the scene's entities), the tick, the id counter,
    /// the random streams, each object (id, owner, spawned and active flags, prefab, layout hash, its replicated fields as
    /// CBOR, the root body state, its bodies' handles, its 2D bodies), each parked object (id, owner, spawned flag, park
    /// reason and tick, prefab, its bodies' handles, its 2D bodies), the physics bytes, the 2D physics bytes, each native
    /// plugin's state (name, version, bytes), each object's instance states (component index, bytes), the
    /// entities (their component types by name and fields, how many of each set, the groups, the slots, the owners, the data
    /// itself), and an FNV-1a 64-bit checksum of all of it.
    /// Little-endian. The physics parts are still the backends' own bytes: they restore only on the same build, and only
    /// into a backend with the same bodies (see RestoreForJoin).
    [[nodiscard]] std::vector<std::uint8_t> SerializeWorldSnapshot(const WorldSnapshot &snapshot);
    /// The inverse. Every length is checked against the bytes present and against kMaxNetworkObjects,
    /// kMaxSerializedSnapshotBytes and the plugin state limits (Plugins::MaxStateBytes, MaxInstanceStateBytes and
    /// MaxTotalStateBytes) before
    /// anything is taken; the error names the first thing wrong. Another format is refused.
    [[nodiscard]] std::expected<WorldSnapshot, std::string> DeserializeWorldSnapshot(std::span<const std::uint8_t> bytes);
    /// The largest serialised snapshot accepted (64 MiB)
    inline constexpr std::size_t kMaxSerializedSnapshotBytes = 64u * 1024u * 1024u;

    /// What RestoreForJoin did
    struct JoinRestoreResult
    {
        /// The physics part was restored exactly (RestoreState took it); false: the bodies were put back from the
        /// per-object body states, which is not the same simulation (contact caches, sleep timers, bodies of objects
        /// that are not networked are not carried)
        bool exactPhysics = false;
        /// The 2D part (the snapshot's hasPhysics2d) was taken exactly: Box2D's world is the saved one and every 2D body
        /// here matched one of it. False: this build could not read the Box2D image (the 2D bodies of the networked
        /// objects were put back from their saved poses and velocities), or bodies did not match (lost2d, removed2d)
        bool exactPhysics2d = false;
        /// 2D bodies here that are not the snapshot's (a non-networked object made or renumbered differently): they lost
        /// their body
        std::size_t lost2d = 0;
        /// 2D bodies of the snapshot no component here owns: removed after the restore
        std::size_t removed2d = 0;
        /// This build could not read the snapshot's Box2D image (another Box2D version, precision or layout)
        bool image2dRefused = false;
        std::size_t spawned = 0;
        /// Objects parked here because they are parked in the snapshot (WorldSnapshot::parked): this world's objects
        /// among them count in `removed` too, the instantiated ones do not count in `spawned`
        std::size_t parked = 0;
        std::size_t removed = 0;
        /// Bodies of the instantiated objects the backend was asked to create under the snapshot's handles
        std::size_t bodiesClaimed = 0;
    };

    struct RollbackWorldStats
    {
        std::uint64_t saves = 0;
        std::uint64_t restores = 0;
        /// Objects parked by a restore because they did not exist at the restore point
        std::uint64_t spawnsUndone = 0;
        /// Objects brought back by a restore because they were despawned after the restore point
        std::uint64_t despawnsUndone = 0;
        /// Spawns that took a parked object instead of instantiating a prefab
        std::uint64_t spawnsPooled = 0;
        /// Parked objects destroyed for good
        std::uint64_t released = 0;
    };

    /**
     * The rollback world contract (design 4.4) applied to one NetworkWorld and, optionally, the physics backend of its
     * scene.
     *
     * SIM STATE = what a snapshot holds: the net id set and each object's owner, spawn flag, prefab, active flag and every
     * replicated field (NetworkTransform included), the id counter, the global seeded RNG stream, the physics world
     * (IPhysicsBackend::SaveState), the state of every native plugin with state callbacks (StatePlugins), the scene's
     * entities (docs/entities.html#rollback) and the own state of each plugin component instance with instance state
     * callbacks on a net object's root (docs/netcode.html#component-state). Lua script state is part of it only through the script's declared replicated fields
     * (LuaComponent::SerializeReplicated), exactly as the design asks; locals, closures and coroutines are not captured.
     * Everything else (audio, particles, UI, a component's non-replicated fields) is presentation, rebuilt from sim state or
     * left alone.
     *
     * SPAWN AND DESPAWN go through Spawn and Despawn so a rollback can undo them. A despawn PARKS the object (inactive,
     * unregistered, nothing destroyed) until ReleaseConfirmed says no snapshot still needs it. A restore parks the objects
     * that did not exist at the restore point and unparks the ones that did, so a Rigidbody's body keeps its handle and the
     * physics parked-body contract holds (the enabled bodies at Restore are the ones at Save). A resimulation that spawns
     * the same prefab under the same id takes the parked object back (the pool) and resets its transform and replicated
     * fields to what they were right after instantiation, the local transforms of its whole hierarchy too, and every
     * Rigidbody in it (on the root or on a child) to its pose with no velocity (each body keeps its handle, which is what
     * keeps the handle numbering, and so HashState, equal to a run that never rolled back). An object whose hierarchy
     * changed shape since it was instantiated (children added or removed) is not reused: it is destroyed and a fresh
     * instance is made.
     *
     * Call Save and Restore only at a tick boundary, after a complete step (the physics backend needs its collision
     * callbacks processed, the scene its attach and destroy queues). Restore also calls SyncTransforms on the backend.
     * Single-threaded, like the scene.
     */
    class RollbackWorld
    {
    public:
        /// `physics` may be null (a world with no physics, or a backend that cannot snapshot: then the snapshot has no
        /// physics part and Restore leaves the backend alone). The native plugins with state callbacks that are loaded
        /// now become StatePlugins: load a project's plugins before the session starts.
        RollbackWorld(NetworkWorld &world, Physics::IPhysicsBackend *physics);
        RollbackWorld(const RollbackWorld &) = delete;
        RollbackWorld &operator=(const RollbackWorld &) = delete;

        /// Writes the state before tick `tick` into `out` (replacing it). False, with the reason in LastError, when the
        /// physics backend refuses to save, or a plugin's or a plugin component instance's save fails or writes past its
        /// limit (also logged).
        [[nodiscard]] bool Save(std::uint32_t tick, WorldSnapshot &out);

        /// Puts a snapshot back. Everything that can be refused is checked first and nothing changes in that case: an
        /// object of the snapshot that is neither registered nor parked (released too early), a layout that changed, or
        /// plugin states that are not of exactly StatePlugins, by name and version, or an instance state for a component
        /// that is not a plugin component with instance state callbacks and an instance. A failure inside the physics
        /// restore, a plugin's load or an instance's load (after the objects were rewound) is reported too, and the
        /// world is then not usable: the session must stop. The instances load after the physics, the plugins last; an
        /// instance the snapshot holds no state for (it did not exist yet) goes back to its state after on_attach.
        [[nodiscard]] std::expected<void, std::string> Restore(const WorldSnapshot &snapshot);

        /// A late joiner or spectator (netcode C6) takes a snapshot another peer made, into a world bound to the same
        /// scene: registered objects the snapshot does not hold are despawned and the destroy queue runs (their bodies
        /// go, so their slots are free), spawned objects it holds and this world does not are instantiated under their
        /// ids, and the attach queue runs with the backend told to create each of their Rigidbodies' bodies under the
        /// handle the snapshot names for it (IPhysicsBackend::ClaimBodyHandles: the same slot, generation and so Jolt id
        /// as on the peer that saved it, which makes the bodies match even after bodies were destroyed and recreated
        /// there), then the objects, fields, id counter and random streams are restored as by Restore. The physics part
        /// goes to RestoreState; when the backend still refuses it (its bodies are not the ones of the snapshot: a claimed
        /// slot was taken here by a body the other peer does not have, a scene object's body has another handle here, a
        /// body of a non-networked object differs) the bodies of the objects' root Rigidbodies are set from the
        /// snapshot's body states instead and exactPhysics is false (RollbackRuntime then ends a spectator's session
        /// unless the host allows it, RollbackRuntimeOptions::allowInexactPhysics). The objects parked in the snapshot
        /// (WorldSnapshot::parked) are parked here too, made from their prefab first when this world lacks them, so the
        /// physics worlds hold their disabled bodies as the other peer's do. The 2D part goes last: the 2D bodies of the
        /// networked objects (live and parked) take the handles the snapshot gives them
        /// (Physics2DWorld::RestoreStateForJoin) and Box2D's world becomes the saved one; exactPhysics2d says whether every
        /// 2D body matched, and when this build cannot read the Box2D image the networked objects' 2D bodies are put back
        /// from their saved poses and velocities instead. Errors: a scene object of the snapshot missing here, a prefab
        /// that does not instantiate, a 2D part with no 2D world here or a 2D world here and no 2D part, a 2D state that
        /// broke the world, anything Restore refuses. A peer whose plugins with state callbacks are not the snapshot's
        /// (one missing here, one more here, or another version) is refused before anything changes.
        [[nodiscard]] std::expected<JoinRestoreResult, std::string> RestoreForJoin(const WorldSnapshot &snapshot);

        /// The simulation spawns `prefab` for `owner` at tick `tick`: the next net id, a parked object of that id and
        /// prefab if there is one, else a new instance. Use this instead of NetworkWorld::AllocateId + SpawnInstance in
        /// simulation code under rollback.
        [[nodiscard]] std::expected<NetworkObject *, std::string> Spawn(std::string_view prefab, ClientId owner,
                                                                       std::uint32_t tick);

        /// Activates the pooled objects Spawn handed out inactive (those with a Rigidbody), with their bodies at the pose
        /// the game gave them and no velocity. Call it where the scene's attach queue runs: after the tick's logic has
        /// set the poses and before the physics step (a fresh instance gets its body there), and again at the end of the
        /// tick before Save (a no-op when nothing is waiting). RollbackRuntime does both.
        void CommitSpawns();

        /// The simulation despawns `id` at tick `tick` (parks it). False when it is not registered.
        bool Despawn(NetworkId id, std::uint32_t tick);

        /// Destroys the despawned objects no snapshot at or after `oldestSnapshotTick` can need (parked before that
        /// tick). Returns how many.
        std::size_t ReleaseConfirmed(std::uint32_t oldestSnapshotTick);

        /// Destroys the parked objects a rollback undid the spawn of and the resimulation did not spawn again. Call it
        /// when a resimulation has caught up. Returns how many.
        std::size_t ReleasePool();

        /// Registers a simulation-owned random stream (a game's own DeterministicRandom) so snapshots keep its state. The
        /// stream must outlive this object. Register before the first Save; the global stream (Random::Seed) is always
        /// covered.
        void AddRandomStream(Math::DeterministicRandom &stream) { _streams.push_back(&stream); }

        /// The native plugins whose state Save, Restore and RestoreForJoin cover, ordered by name
        [[nodiscard]] const std::vector<const Plugins::Plugin *> &StatePlugins() const noexcept { return _statePlugins; }
        /// Replaces them (those of `plugins` that have state callbacks; they must outlive this object), for a host that
        /// keeps its own list. Call it before the first Save.
        void SetStatePlugins(std::span<const Plugins::Plugin *const> plugins);

        /// What a Join or Spectate lists (Plugins::HandshakePlugins): StatePlugins and the loaded plugins with a component
        /// type that has instance state callbacks, ordered by name
        [[nodiscard]] std::vector<const Plugins::Plugin *> HandshakePlugins() const;

        [[nodiscard]] NetworkWorld &World() noexcept { return _world; }
        [[nodiscard]] const NetworkWorld &World() const noexcept { return _world; }
        [[nodiscard]] const RollbackWorldStats &Stats() const noexcept { return _stats; }
        [[nodiscard]] const std::string &LastError() const noexcept { return _lastError; }
        [[nodiscard]] LayoutCache &Layouts() noexcept { return _layouts; }

    private:
        struct Pristine
        {
            ObjectValues values;
            bool active = true;
            /// The root's local transform right after instantiation (nullopt: it has no Positionable)
            std::optional<Transform> transform;
            /// The same for every descendant, in GetChildrenRecursive order
            std::vector<std::optional<Transform>> descendants;
        };

        [[nodiscard]] bool PhysicsActive() const;
        /// Whether the snapshot's plugin states are of exactly StatePlugins
        [[nodiscard]] std::expected<void, std::string> CheckPluginStates(const WorldSnapshot &snapshot) const;
        /// Restore; not `whole`: without the 2D part and the entities, which RestoreForJoin puts back itself, renamed
        [[nodiscard]] std::expected<void, std::string> RestoreImpl(const WorldSnapshot &snapshot, bool whole);
        /// A pooled object's Rigidbodies (the root's and its descendants') go back to their poses with zero velocities
        /// and awake
        void ResetBody(GameObject &gameObject) const;
        /// The components on `root` (plugin components and simulated Animators) whose instance state a snapshot covers, with their component index
        void InstanceComponents(GameObject &root,
                                std::vector<std::pair<std::uint32_t, Component *>> &out) const;
        /// Writes each covered instance's state of `root` into `object` and `out.instanceBytes`; `used` counts the bytes
        /// of all plugins and instances so far. False with _lastError set on a failure.
        [[nodiscard]] bool SaveInstances(GameObject &root, WorldSnapshot::Object &object, WorldSnapshot &out,
                                         std::size_t &used);
        /// Whether the snapshot's instance states of `saved` fit `root` (each names a covered plugin component with an
        /// instance)
        [[nodiscard]] std::expected<void, std::string> CheckInstances(GameObject &root, const WorldSnapshot &snapshot,
                                                                      const WorldSnapshot::Object &saved) const;
        /// Loads each instance state of `saved` into `root`'s components, and resets those it holds none for
        [[nodiscard]] std::expected<void, std::string> LoadInstances(GameObject &root, const WorldSnapshot &snapshot,
                                                                     const WorldSnapshot::Object &saved);
        void ForgetStalePristine();

        NetworkWorld &_world;
        Physics::IPhysicsBackend *_physics;
        LayoutCache _layouts;
        std::vector<Math::DeterministicRandom *> _streams;
        std::vector<const Plugins::Plugin *> _statePlugins;
        /// The plugin save failure logged last, so one that repeats (a spectator's request asked again) is logged once
        std::string _loggedPluginError;
        /// Whether a snapshot's instance states passed Plugins::InstanceStateWarnBytes (warned once)
        bool _warnedInstanceBytes = false;
        /// Pooled objects waiting for CommitSpawns
        std::vector<std::uint32_t> _uncommitted;
        /// By net id: the replicated fields of a spawned object right after it was instantiated
        std::map<std::uint32_t, Pristine> _pristine;
        RollbackWorldStats _stats;
        std::string _lastError;
    };
}

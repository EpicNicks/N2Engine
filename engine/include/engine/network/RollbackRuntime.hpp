#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/network/LockstepRuntime.hpp"
#include "engine/network/NetworkSettings.hpp"
#include "engine/network/RollbackWorld.hpp"
#include "engine/network/SessionEntities.hpp"
#include "engine/network/n2net/Transport.hpp"

namespace N2Engine
{
    class Scene;
}

namespace N2Engine::Physics
{
    class IPhysicsBackend;
}

namespace N2Engine::Network
{
    class NetworkWorld;

    struct RollbackRuntimeOptions
    {
        /// The session's options as for a LockstepRuntime: protocolId, layout, peerName, scene, seed, reportPath,
        /// sampleInput, observer, spectate, eventPolicy, predict and the timeouts are the host's. applyTick, if set, is
        /// the host's hook that runs first in every tick (confirmed, predicted or resimulated) with that tick's inputs: it
        /// hands them to the game (where its FixedUpdate reads them). The runtime sets rollbackWindow (from the settings),
        /// save, restore, confirmed, resimulated, join, buildTree, describeField and ownsTickCounter itself; a confirmed or
        /// resimulated hook given here still runs, after the runtime's own.
        LockstepRuntimeOptions session;
        /// Hand Application's fixed-step loop to the session (Application::SetFixedTickDriver) from construction to
        /// destruction. Off: the host calls Update itself (a headless host or a test) and ticks still run through
        /// Application::StepTicks.
        bool driveApplication = true;
        /// The microsecond clock Update is called with when the Application drives it (steady_clock by default; a test
        /// gives the simulator's virtual clock)
        std::function<std::uint64_t()> clock;
        /// A spectator whose backend refuses the snapshot's physics part even after RestoreForJoin made its bodies the
        /// snapshot's (exactPhysics false: the bodies were set from per-object body states, which is not the same
        /// simulation, and a spectator reports no roots, so a drift would go unnoticed) ends its session as Failed. True
        /// runs it anyway, with a warning (a view that may drift; a spectator promoted later reports roots, so the relay
        /// would then catch a drift as a desync). The same holds for the 2D part (exactPhysics2d false: this build could
        /// not read the Box2D image, or 2D bodies did not match).
        bool allowInexactPhysics = false;
    };

    /**
     * The relay-connected rollback runtime (netcode C5) and what wires it into the engine: a LockstepRuntime (the
     * connection to the LockstepRelay, the bundles, the drop and stop, the desync flow) in the mode the project's
     * network settings select (RollbackWindowFor: network.deterministic.mode rollback runs a RollbackSession with
     * deterministic.rollbackWindow, lockstep runs the lockstep scheduler), a RollbackWorld over the scene's NetworkWorld
     * and its physics backend, and Application's own fixed loop:
     *   - each tick (confirmed, predicted, or resimulated) sets the tick counter to the tick (so Time::GetTick() inside a
     *     resimulated tick is what it was the first time: the tick in the host's hook, tick + 1 in FixedUpdate), runs the
     *     host's applyTick, then Application::StepTicks(1), then the end of the tick a snapshot needs: the attach queue,
     *     RollbackWorld::CommitSpawns, the destroy queue, the components that make entities (SessionEntities);
     *   - save and restore are RollbackWorld::Save and Restore, the confirmed hook releases despawned objects no snapshot
     *     needs (ReleaseConfirmed), the resimulated hook the unclaimed pool (ReleasePool);
     *   - the state-hash tree is BuildStateHashTree of the NetworkWorld WITH the physics leaf (HashSimulatedState, which
     *     skips parked bodies) and a leaf for each native plugin with state callbacks (RollbackWorld::StatePlugins), so a
     *     rollback peer and a lockstep peer of this runtime hash a confirmed tick alike;
     *   - the Join or Spectate lists those same plugins by name and version (session.statePlugins, read when the link
     *     to the relay is up), so a relay refuses a peer whose set is not the session's at the join (PluginMismatch);
     *   - a spectator (session.spectate) starts from a player's snapshot through RollbackWorld::RestoreForJoin; a restore
     *     whose physics part the backend refused ends the session unless allowInexactPhysics (CheckJoinPhysics);
     *   - with driveApplication, Application::Tick calls Update with the frame's delta in place of its fixed steps;
     *   - at construction, the scene's Lua scripts are linted once (LuaStateWarnings): each script whose tick callbacks
     *     keep state outside its replicated fields is logged as a warning, in lockstep mode too (a late joiner and a
     *     promoted spectator start from a snapshot, so such state differs there as after a rollback); so are the native
     *     plugin component types on its net objects whose instances have no state callbacks (PluginInstanceWarnings).
     *
     * Rollback needs a backend that can snapshot: with a physics backend whose SupportsSnapshot is false the runtime
     * runs lockstep and logs why. A network preset's simulation mode must be on (Application::Init sets it from
     * network.preset; with SimulationMode::None the constructor switches to Deterministic). The NetworkWorld must be bound
     * to the current scene and stay so. Single-threaded, like the scene.
     */
    class RollbackRuntime
    {
    public:
        RollbackRuntime(N2Net::ITransport &transport, NetworkWorld &world, Physics::IPhysicsBackend *physics,
                        const NetworkSettings &settings, RollbackRuntimeOptions options);
        ~RollbackRuntime();
        RollbackRuntime(const RollbackRuntime &) = delete;
        RollbackRuntime &operator=(const RollbackRuntime &) = delete;

        /// One pass of the session (what the Application's frame calls with driveApplication)
        void Update(std::uint64_t nowMicros, double unscaledDeltaSeconds);

        [[nodiscard]] LockstepRuntime &Session() noexcept { return *_runtime; }
        [[nodiscard]] const LockstepRuntime &Session() const noexcept { return *_runtime; }
        [[nodiscard]] RollbackWorld &World() noexcept { return _rollback; }
        /// The window the session runs with: 0 is lockstep
        [[nodiscard]] std::uint32_t RollbackWindow() const noexcept { return _window; }
        /// A spectator's join, once its snapshot was applied
        [[nodiscard]] const std::optional<JoinRestoreResult> &JoinResult() const noexcept { return _join; }
        /// Ticks the Application ran for the session (resimulated ones included)
        [[nodiscard]] std::uint64_t TicksStepped() const noexcept { return _ticksStepped; }

        /// What a spectator's join does with RestoreForJoin's result (the session's join hook): nothing to say for an
        /// exact restore or a snapshot without a physics part; an error (which fails the session) for an inexact one,
        /// unless `allowInexactPhysics`, which logs a warning instead. The 2D part (snapshotHasPhysics2d, exactPhysics2d)
        /// follows the same rule.
        [[nodiscard]] static std::expected<void, std::string> CheckJoinPhysics(const JoinRestoreResult &joined,
                                                                               bool snapshotHasPhysics,
                                                                               bool allowInexactPhysics,
                                                                               bool snapshotHasPhysics2d = false);

        /// The load-time lint of netcode design 9.2 (the N7 contract: state a rollback, a late joiner or a promoted
        /// spectator needs must be a declared `replicated = true` field): for each script of the scene, once per script
        /// file (and per networked or not), one line naming the file and every place its tick callbacks keep state a
        /// WorldSnapshot does not hold (LuaComponent::FindTickStateOutsideSnapshot, LintTickState). Empty when nothing is
        /// found. The constructor logs each as a warning, once per session.
        [[nodiscard]] static std::vector<std::string> LuaStateWarnings(const Scene &scene);

        /// Native plugin component types whose instances are outside snapshots (docs/netcode.html#component-state): one
        /// line per type that has create_instance and no instance state callbacks and is on the root of one of `world`'s
        /// net objects. Empty when there is none. The constructor logs each as a warning, once per session.
        [[nodiscard]] static std::vector<std::string> PluginInstanceWarnings(const NetworkWorld &world);

    private:
        bool RunTick(const N2Net::TickInputs &inputs, std::uint32_t slotCount);

        NetworkWorld &_world;
        Physics::IPhysicsBackend *_physics;
        RollbackWorld _rollback;
        SessionEntities _entities;
        std::uint32_t _window = 0;
        bool _drives = false;
        std::function<bool(const N2Net::TickInputs &, std::uint32_t)> _hostApply;
        std::function<std::uint64_t()> _clock;
        std::optional<JoinRestoreResult> _join;
        std::uint64_t _ticksStepped = 0;
        std::unique_ptr<LockstepRuntime> _runtime;
    };
}

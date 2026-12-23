#include "engine/network/RollbackRuntime.hpp"

#include <chrono>
#include <format>
#include <memory>
#include <set>
#include <utility>

#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/NetworkWorld.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/network/StateHash.hpp"
#include "engine/physics/IPhysicsBackend.hpp"
#include "engine/sceneManagement/Scene.hpp"

namespace N2Engine::Network
{
    static_assert(kMaxRollbackWindow == 15, "RollbackWindowFor clamps to the session's window bound");

    RollbackRuntime::RollbackRuntime(N2Net::ITransport &transport, NetworkWorld &world, Physics::IPhysicsBackend *physics,
                                     const NetworkSettings &settings, RollbackRuntimeOptions options)
        : _world(world), _physics(physics), _rollback(world, physics), _entities(world)
    {
        _window = RollbackWindowFor(settings);
        if (_window > 0 && _physics != nullptr && !_physics->SupportsSnapshot())
        {
            Logger::Warn(std::format("network.deterministic.mode is rollback but the physics backend cannot snapshot its "
                                     "world: the session runs lockstep (rollback window {} ignored)",
                                     _window));
            _window = 0;
        }

        Application &app = Application::GetInstance();
        if (!app.GetSimulationClock().IsNetworked())
        {
            // A tick of the session is a network tick: the attach queue at its boundary, the fixed step unscaled
            app.SetSimulationMode(SimulationMode::Deterministic);
        }

        LockstepRuntimeOptions session = std::move(options.session);
        _hostApply = std::move(session.applyTick);
        _clock = options.clock ? std::move(options.clock) : std::function<std::uint64_t()>(
                                                                []
                                                                {
                                                                    return static_cast<std::uint64_t>(
                                                                        std::chrono::duration_cast<std::chrono::microseconds>(
                                                                            std::chrono::steady_clock::now().time_since_epoch())
                                                                            .count());
                                                                });
        session.rollbackWindow = _window;
        // The runtime sets the counter itself, around Application's own BeginTick
        session.ownsTickCounter = false;
        session.applyTick = [this](const N2Net::TickInputs &inputs, const std::uint32_t slots) { return RunTick(inputs, slots); };
        session.save = [this](const std::uint32_t tick, WorldSnapshot &out) { return _rollback.Save(tick, out); };
        session.restore = [this](const WorldSnapshot &snapshot) { return _rollback.Restore(snapshot); };
        session.confirmed = [this, hook = std::move(session.confirmed)](const std::uint32_t first)
        {
            (void)_rollback.ReleaseConfirmed(first);
            if (hook)
            {
                hook(first);
            }
        };
        session.resimulated = [this, hook = std::move(session.resimulated)]
        {
            (void)_rollback.ReleasePool();
            if (hook)
            {
                hook();
            }
        };
        session.join = [this, allowInexact = options.allowInexactPhysics](
                           const WorldSnapshot &snapshot) -> std::expected<void, std::string>
        {
            const SessionEntities::Tick changing(_entities); // objects are made and destroyed, maybe with their entities
            auto joined = _rollback.RestoreForJoin(snapshot);
            if (!joined)
            {
                return std::unexpected(joined.error());
            }
            _join = *joined;
            return CheckJoinPhysics(*joined, snapshot.hasPhysics, allowInexact, snapshot.hasPhysics2d);
        };
        session.buildTree = [this](const std::uint32_t tick)
        { return BuildStateHashTree(_world, _rollback.Layouts(), tick, _physics, _rollback.StatePlugins()); };
        session.describeField = [this](const std::uint32_t objectId, const std::uint16_t fieldId)
        { return DescribeHashedField(_world, _rollback.Layouts(), objectId, fieldId, _rollback.StatePlugins()); };
        // The plugins the snapshots and the hash cover, read when the join is sent (after a host's SetStatePlugins), and
        // those with component instance state (#546)
        session.statePlugins = [this] { return ToPluginVersions(_rollback.HandshakePlugins()); };

        _runtime = std::make_unique<LockstepRuntime>(transport, std::move(session));

        // Design 9.2 option A: the contract is kept (only replicated fields are in a snapshot), and a script that keeps
        // tick state elsewhere is named once per session
        if (const Scene *const scene = _world.GetScene(); scene != nullptr)
        {
            for (const std::string &line : LuaStateWarnings(*scene))
            {
                Logger::Warn(std::format(
                    "network.deterministic.mode {}: a script keeps tick state a snapshot does not hold, so a {} starts "
                    "without it and the desync detector stops the session once it shows in the hash: {}. Keep such "
                    "state in a field declared `replicated = true` (docs/netcode.html, Lua state)",
                    _window > 0 ? "rollback" : "lockstep",
                    _window > 0 ? "rollback, a late joiner or a promoted spectator" : "late joiner or a promoted spectator",
                    line));
            }
        }

        for (const std::string &line : PluginInstanceWarnings(_world))
        {
            Logger::Warn(std::format("network.deterministic.mode {}: {}", _window > 0 ? "rollback" : "lockstep", line));
        }

        if (options.driveApplication)
        {
            _drives = true;
            app.SetFixedTickDriver([this](const double delta) { Update(_clock(), delta); });
        }
    }

    RollbackRuntime::~RollbackRuntime()
    {
        if (_drives)
        {
            Application::GetInstance().SetFixedTickDriver(nullptr);
        }
    }

    std::expected<void, std::string> RollbackRuntime::CheckJoinPhysics(const JoinRestoreResult &joined,
                                                                       const bool snapshotHasPhysics,
                                                                       const bool allowInexactPhysics,
                                                                       const bool snapshotHasPhysics2d)
    {
        const bool inexact3D = snapshotHasPhysics && !joined.exactPhysics;
        const bool inexact2D = snapshotHasPhysics2d && !joined.exactPhysics2d;
        if (!inexact3D && !inexact2D)
        {
            return {};
        }
        const std::string what2D =
            !inexact2D ? std::string()
            : joined.image2dRefused
                ? std::string("this build could not read the snapshot's Box2D image (another Box2D version, precision or "
                              "layout), so the 2D bodies were put back from their saved poses and velocities")
                : std::format("the 2D physics world took the snapshot's 2D part, but {} 2D bodies here and {} of the "
                              "snapshot did not match (see the log)",
                              joined.lost2d, joined.removed2d);
        if (!inexact3D)
        {
            if (allowInexactPhysics)
            {
                Logger::Warn("Spectating: " + what2D + ", so this view may drift from the players' simulation "
                             "(allowInexactPhysics)");
                return {};
            }
            return std::unexpected(what2D + ", so this spectator would run a simulation that may drift from the players' "
                                            "without anything noticing; set RollbackRuntimeOptions::allowInexactPhysics to "
                                            "run such a view anyway");
        }
        if (inexact2D)
        {
            // Both parts are inexact: say so for the 2D one too, then the 3D rule as before
            Logger::Warn("Spectating: " + what2D);
        }
        if (allowInexactPhysics)
        {
            Logger::Warn("Spectating: the physics backend refused the snapshot's physics part (its bodies are not the "
                         "ones of the snapshot); the bodies were set from the objects' body states, so this view may "
                         "drift from the players' simulation (allowInexactPhysics)");
            return {};
        }
        return std::unexpected(std::string(
            "the physics backend refused the snapshot's physics part (its bodies are not the ones of the snapshot, see "
            "the log), so this spectator would run a simulation that may drift from the players' without anything "
            "noticing; set RollbackRuntimeOptions::allowInexactPhysics to run such a view anyway"));
    }

    std::vector<std::string> RollbackRuntime::LuaStateWarnings(const Scene &scene)
    {
        std::vector<std::string> lines;
        // A script file's class is the same on every object; whether its replicated fields are in a snapshot is not
        std::set<std::pair<std::string, bool>> done;
        for (const std::shared_ptr<GameObject> &object : scene.GetAllGameObjects())
        {
            if (!object)
            {
                continue;
            }
            const bool networked = !object->GetComponents<NetworkObject>().empty();
            for (const Scripting::LuaComponent *script : object->GetComponents<Scripting::LuaComponent>())
            {
                const std::string path = script->GetScriptPath().ToString();
                if (path.empty() || !done.emplace(path, networked).second)
                {
                    continue;
                }
                const std::vector<std::string> findings = script->FindTickStateOutsideSnapshot(networked);
                if (findings.empty())
                {
                    continue;
                }
                std::string line = path;
                if (!networked)
                {
                    line += " (on an object without a NetworkObject, so none of its fields is in a snapshot)";
                }
                line += ": ";
                for (std::size_t i = 0; i < findings.size(); ++i)
                {
                    line += (i == 0 ? "" : "; ") + findings[i];
                }
                lines.push_back(std::move(line));
            }
        }
        return lines;
    }

    std::vector<std::string> RollbackRuntime::PluginInstanceWarnings(const NetworkWorld &world)
    {
        std::vector<std::string> lines;
        std::set<const Plugins::PluginComponentType *> done;
        for (const auto &entry : world.Objects())
        {
            if (entry.second == nullptr)
            {
                continue;
            }
            for (const std::unique_ptr<Component> &component : entry.second->GetGameObject().GetAllComponents())
            {
                const auto *const plugin = dynamic_cast<const Plugins::PluginComponent *>(component.get());
                const Plugins::PluginComponentType *const type = plugin != nullptr ? plugin->GetType() : nullptr;
                if (type == nullptr || type->functions.create_instance == nullptr || type->HasInstanceState() ||
                    !done.insert(type).second)
                {
                    continue;
                }
                lines.push_back(std::format(
                    "plugin component '{}' is on net object {} and its instance memory (what create_instance made) is in "
                    "no snapshot and no state hash: a rollback does not rewind it, a late joiner does not receive it and a "
                    "difference between peers goes unnoticed. Give the type save_instance and load_instance, or keep "
                    "the state in replicated fields (docs/netcode.html#component-state)",
                    type->typeName, entry.first));
            }
        }
        return lines;
    }

    void RollbackRuntime::Update(const std::uint64_t nowMicros, const double unscaledDeltaSeconds)
    {
        _runtime->Update(nowMicros, unscaledDeltaSeconds);
    }

    bool RollbackRuntime::RunTick(const N2Net::TickInputs &inputs, const std::uint32_t slotCount)
    {
        Scene *const scene = _world.GetScene();
        if (scene == nullptr || SceneManager::GetCurSceneIndex() == -1 || &SceneManager::GetCurSceneRef() != scene)
        {
            Logger::Error("The network session's scene is not the current scene: the session stops");
            return false;
        }
        SessionEntities::Tick entities(_entities);
        Application &app = Application::GetInstance();
        // The counter is the ticks run before this one (the host's hook sees `tick`); StepTicks' BeginTick makes it
        // tick + 1 inside the tick's FixedUpdate, as the first run saw it
        app.GetSimulationClock().SetTick(inputs.tick);
        if (_hostApply && !_hostApply(inputs, slotCount))
        {
            return false;
        }
        // A pooled spawn is handed out inactive and the game has now set its pose: activate it BEFORE the step, where a
        // fresh instance gets its body (StepTicks runs the attach queue first), or on a resimulation the object would
        // join the physics step, and its FixedUpdate, one tick later than it did the first time
        _rollback.CommitSpawns();
        if (app.StepTicks(1) != 1)
        {
            return false;
        }
        // The tick boundary a snapshot needs: what the tick created is attached (fresh bodies exist), pooled spawns are
        // active, what it destroyed is gone
        scene->ProcessAttachQueue();
        _rollback.CommitSpawns();
        scene->ProcessDestroyed();
        entities.End();
        ++_ticksStepped;
        return true;
    }
}

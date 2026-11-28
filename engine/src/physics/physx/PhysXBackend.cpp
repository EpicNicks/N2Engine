#include "engine/physics/physx/PhysXBackend.hpp"
#include "engine/physics/physx/PhysXGpuSupport.hpp" // N2ENGINE_PHYSX_GPU_PROBE
#include "engine/physics/physx/PhysXLayerFilter.hpp"
#include "engine/physics/IParticleBackend.hpp"
#include "engine/physics/ISoftBodyBackend.hpp"
// The driver interfaces only: InstallParticleDriverForTesting and InstallDeformableDriverForTesting take them by value in every
// build, and MSVC destroys a by-value parameter in the callee, which needs the complete type
#include "engine/particles/PbdDriver.hpp"
#include "engine/softbody/DeformableDriver.hpp"
// The GPU particle and soft-body backends belong to their modules (N2ENGINE_USE_PARTICLES, N2ENGINE_USE_SOFTBODIES, set on
// this file by engine/CMakeLists.txt): a build without one never makes that backend and has none of its code
#ifdef N2ENGINE_PARTICLES_ENABLED
#include "engine/particles/PbdParticleBackend.hpp"
#include "engine/physics/physx/PhysXPbdDriver.hpp"
#endif
#ifdef N2ENGINE_SOFTBODIES_ENABLED
#include "engine/physics/physx/PhysXDeformableDriver.hpp"
#include "engine/softbody/DeformableSoftBodyBackend.hpp"
#endif
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics/ICollider.hpp"
#include "engine/GameObject.hpp"
#include "engine/Component.hpp"
#include "engine/Positionable.hpp"
#include "engine/physics/PhysicsTypes.hpp"
#include "engine/Logger.hpp"
#include "engine/physics/Raycast.hpp"
#include "engine/Layers.hpp"
#include "../QueryUtil.hpp"

#ifdef N2ENGINE_PHYSX_ENABLED
#include <PxPhysicsAPI.h>
#include <extensions/PxDefaultAllocator.h>
#include <extensions/PxDefaultErrorCallback.h>
#include <extensions/PxDefaultCpuDispatcher.h>
#include <extensions/PxDefaultSimulationFilterShader.h>
#include <extensions/PxRigidBodyExt.h>

#include <format>
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <memory>
#include <utility>
#include <vector>

// LoadLibraryW, for the Visual Debugger's connection (PvdInstrumentation, below)
#if N2ENGINE_PHYSX_HAS_PVD && N2ENGINE_PHYSX_GPU_PROBE
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef NOGDI
#define NOGDI
#endif
#include <windows.h>
#endif

using namespace physx;

#endif

namespace N2Engine::Physics
{
#ifdef N2ENGINE_PHYSX_ENABLED

    namespace
    {
        // LayerQueryData, LayerSimulationData, LayersCollide and CollisionEventFilterShader are in
        // PhysXLayerFilter.hpp (shared with the soft-body driver and the tests)

        // The GPU feature backends are held by their interfaces (PhysXBackend.hpp); only this file makes them, so it
        // knows which they are
#ifdef N2ENGINE_PARTICLES_ENABLED
        Particles::PbdParticleBackend &AsPbd(IParticleBackend &backend)
        {
            return static_cast<Particles::PbdParticleBackend &>(backend);
        }
#endif
#ifdef N2ENGINE_SOFTBODIES_ENABLED
        SoftBodies::DeformableSoftBodyBackend &AsDeformable(ISoftBodyBackend &backend)
        {
            return static_cast<SoftBodies::DeformableSoftBodyBackend &>(backend);
        }
#endif

#if N2ENGINE_PHYSX_HAS_PVD
        // What the Visual Debugger is sent. With ePROFILE, a PVD that connects calls PxSetPhysXGpuProfilerCallback, which
        // PhysXGpu_64.dll exports. That DLL is delay-loaded (engine/CMakeLists.txt), so the call would end the process
        // when the file is missing, as in a package of a game with physics.gpu off: profiling is asked for only once the
        // library has loaded, and it then stays loaded
        PxPvdInstrumentationFlags PvdInstrumentation()
        {
#if N2ENGINE_PHYSX_GPU_PROBE
            if (!LoadLibraryW(L"PhysXGpu_64.dll"))
            {
                Logger::Info("PhysX Visual Debugger: no profiling data, because PhysXGpu_64.dll could not be loaded");
                return PxPvdInstrumentationFlag::eDEBUG | PxPvdInstrumentationFlag::eMEMORY;
            }
#endif
            return PxPvdInstrumentationFlag::eALL;
        }
#endif

        int LayerOf(const ICollider *collider)
        {
            return collider ? collider->GetGameObject().GetLayer() : Layers::Default;
        }

        // Without a filter callback every raycast hit is blocking, so RaycastAll returned one hit
        class TouchAllHitsFilter final : public PxQueryFilterCallback
        {
        public:
            explicit TouchAllHitsFilter(const bool ignoreTriggers = false) : _ignoreTriggers(ignoreTriggers) {}

            PxQueryHitType::Enum preFilter(const PxFilterData &, const PxShape *shape, const PxRigidActor *,
                                           PxHitFlags &) override
            {
                if (_ignoreTriggers && shape && (shape->getFlags() & PxShapeFlag::eTRIGGER_SHAPE))
                {
                    return PxQueryHitType::eNONE;
                }
                return PxQueryHitType::eTOUCH;
            }

            PxQueryHitType::Enum postFilter(const PxFilterData &, const PxQueryHit &, const PxShape *,
                                            const PxRigidActor *) override
            {
                return PxQueryHitType::eTOUCH;
            }

        private:
            bool _ignoreTriggers;
        };

        // A closest-hit query that skips trigger shapes (QueryTriggers::Ignore)
        class IgnoreTriggersFilter final : public PxQueryFilterCallback
        {
        public:
            PxQueryHitType::Enum preFilter(const PxFilterData &, const PxShape *shape, const PxRigidActor *,
                                           PxHitFlags &) override
            {
                if (shape && (shape->getFlags() & PxShapeFlag::eTRIGGER_SHAPE))
                {
                    return PxQueryHitType::eNONE;
                }
                return PxQueryHitType::eBLOCK;
            }

            PxQueryHitType::Enum postFilter(const PxFilterData &, const PxQueryHit &, const PxShape *,
                                            const PxRigidActor *) override
            {
                return PxQueryHitType::eBLOCK;
            }
        };

        // Rigidbody::SetMass clamps, but a deserialized mass reaches the backend unchecked; zero would
        // make a dynamic body immovable and a negative or non-finite one is invalid in PhysX
        float SanitizedMass(const float mass)
        {
            if (mass > 0.0f && std::isfinite(mass))
            {
                return mass;
            }

            Logger::Warn(std::format("Invalid Rigidbody mass {}, using 1", mass));
            return 1.0f;
        }

        // ===== Scene queries (J5) =====
        // The most hits one RaycastAll, sweep or overlap collects (PhysX needs a buffer of a fixed size)
        constexpr PxU32 kMaxQueryHits = 1024;

        // A hit together with where it sits in QueryRules' order
        template <typename HitType>
        struct LocatedHit
        {
            HitType px;
            PhysicsBodyHandle handle;
            std::size_t colliderOrder = 0;
        };

        template <typename HitType>
        QueryUtil::HitKey KeyOfLocated(const LocatedHit<HitType> &located)
        {
            return QueryUtil::KeyOf(located.px.distance, located.handle, located.colliderOrder);
        }

        // Runs a query into a touch buffer and returns every hit it reported, block included. `full` (when given) tells
        // whether the buffer filled up, so hits may be missing. The buffer is a per-thread scratch kept between queries
        // (nothing the query calls uses it, and the hits are copied out before this returns).
        template <typename HitType, typename Buffer, typename Run>
        std::vector<HitType> CollectHits(Run &&run, bool *full = nullptr)
        {
            thread_local std::vector<HitType> storage;
            if (storage.size() < kMaxQueryHits)
            {
                storage.resize(kMaxQueryHits);
            }
            Buffer result(storage.data(), kMaxQueryHits);
            run(result);
            if (full)
            {
                *full = result.nbTouches >= kMaxQueryHits;
            }
            std::vector<HitType> hits;
            hits.reserve(static_cast<std::size_t>(result.nbTouches) + 1);
            for (PxU32 i = 0; i < result.nbTouches; ++i)
            {
                hits.push_back(result.touches[i]);
            }
            if (result.hasBlock)
            {
                hits.push_back(result.block);
            }
            return hits;
        }

        // The hits that belong to a live collider of the backend, with their place in the order
        template <typename HitType, typename Locate>
        std::vector<LocatedHit<HitType>> LocateHits(const std::vector<HitType> &hits, Locate &&locate)
        {
            std::vector<LocatedHit<HitType>> located;
            located.reserve(hits.size());
            for (const HitType &hit : hits)
            {
                LocatedHit<HitType> entry;
                entry.px = hit;
                if (locate(hit, entry.handle, entry.colliderOrder))
                {
                    located.push_back(entry);
                }
            }
            return located;
        }

        // The nearest hit of a query, ties broken by handle (QueryRules). `touching(maxDistance, &full)` runs the query
        // for every hit up to maxDistance; when its buffer did not fill, that is every hit and the nearest is picked from
        // them with one query. A full buffer is not promised to hold the nearest hit, so then `blocking(nearest)` runs
        // the query for its single nearest hit and `touching` again up to the tie distance of it.
        template <typename HitType, typename Blocking, typename Touching, typename Locate>
        bool FindNearest(Blocking &&blocking, Touching &&touching, Locate &&locate, const float limit,
                         LocatedHit<HitType> &best)
        {
            bool full = false;
            std::vector<HitType> candidates = touching(limit, &full);
            if (full)
            {
                HitType nearest;
                if (!blocking(nearest))
                {
                    return false;
                }
                candidates = touching((std::min)(nearest.distance + QueryRules::kQueryTieTolerance, limit), &full);
                candidates.push_back(nearest);
            }
            std::vector<LocatedHit<HitType>> located = LocateHits(candidates, locate);
            std::vector<QueryUtil::HitKey> keys;
            keys.reserve(located.size());
            for (const LocatedHit<HitType> &entry : located)
            {
                keys.push_back(KeyOfLocated(entry));
            }
            const std::size_t index = QueryUtil::PickClosest(keys);
            if (index == SIZE_MAX)
            {
                return false;
            }
            best = located[index];
            return true;
        }

        PxVec3 ToPx(const Math::Vector3 &v)
        {
            return PxVec3(v.x, v.y, v.z);
        }

        // A query shape for PhysX: its geometry (a sphere for a capsule of no length) and pose. A capsule lies along
        // the local X axis in PhysX.
        struct PxQueryShape
        {
            PxSphereGeometry sphere;
            PxBoxGeometry box;
            PxCapsuleGeometry capsule;
            enum class Kind : std::uint8_t
            {
                Sphere,
                Box,
                Capsule
            } kind = Kind::Sphere;
            PxTransform pose;

            [[nodiscard]] const PxGeometry &Geometry() const
            {
                switch (kind)
                {
                case Kind::Box:
                    return box;
                case Kind::Capsule:
                    return capsule;
                case Kind::Sphere:
                    break;
                }
                return sphere;
            }
        };

        PxQueryShape MakeSphereQueryShape(const Math::Vector3 &center, const float radius)
        {
            PxQueryShape shape;
            shape.sphere = PxSphereGeometry(radius);
            shape.pose = PxTransform(ToPx(center));
            return shape;
        }

        PxQueryShape MakeCapsuleQueryShape(const QueryUtil::CapsuleFrame &frame, const float radius)
        {
            if (!(frame.halfLength > 1e-5f))
            {
                return MakeSphereQueryShape(frame.center, radius);
            }
            PxQueryShape shape;
            shape.kind = PxQueryShape::Kind::Capsule;
            shape.capsule = PxCapsuleGeometry(radius, frame.halfLength);
            const QueryUtil::ShortestRotation turn =
                QueryUtil::RotationBetween(Math::Vector3(1.0f, 0.0f, 0.0f), frame.axis);
            shape.pose = PxTransform(ToPx(frame.center), PxQuat(turn.x, turn.y, turn.z, turn.w));
            return shape;
        }

        PxQueryShape MakeBoxQueryShape(const Math::Vector3 &center, const Math::Vector3 &halfExtents,
                                       const Math::Quaternion &rotation)
        {
            PxQueryShape shape;
            shape.kind = PxQueryShape::Kind::Box;
            shape.box = PxBoxGeometry(ToPx(halfExtents));
            PxQuat turn(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW());
            turn.normalize();
            shape.pose = PxTransform(ToPx(center), turn);
            return shape;
        }

        // A sweep of `shape` along `sweep`: the nearest hit, ties broken by handle
        template <typename Locate>
        bool SweepNearest(PxScene &scene, const PxQueryShape &shape, const QueryUtil::Sweep &sweep,
                          const uint32_t layerMask, const bool ignoreTriggers, Locate &&locate,
                          LocatedHit<PxSweepHit> &best)
        {
            const PxVec3 pxDir = ToPx(sweep.direction);
            const auto blocking = [&](PxSweepHit &nearest)
            {
                PxSweepBuffer buffer;
                PxQueryFilterData filterData;
                filterData.data.word0 = layerMask;
                IgnoreTriggersFilter skipTriggers;
                PxQueryFilterCallback *callback = nullptr;
                if (ignoreTriggers)
                {
                    filterData.flags |= PxQueryFlag::ePREFILTER;
                    callback = &skipTriggers;
                }
                if (scene.sweep(shape.Geometry(), shape.pose, pxDir, sweep.distance, buffer, PxHitFlag::eDEFAULT,
                                filterData, callback) &&
                    buffer.hasBlock)
                {
                    nearest = buffer.block;
                    return true;
                }
                return false;
            };
            const auto touching = [&](const float upTo, bool *full)
            {
                return CollectHits<PxSweepHit, PxSweepBuffer>([&](PxSweepBuffer &buffer)
                {
                    PxQueryFilterData filterData;
                    filterData.data.word0 = layerMask;
                    filterData.flags |= PxQueryFlag::ePREFILTER;
                    TouchAllHitsFilter touchAll(ignoreTriggers);
                    scene.sweep(shape.Geometry(), shape.pose, pxDir, upTo, buffer, PxHitFlag::eDEFAULT, filterData,
                                &touchAll);
                }, full);
            };
            return FindNearest<PxSweepHit>(blocking, touching, locate, sweep.distance, best);
        }
    }

    PhysXBackend::PhysXBackend()
    {
        // The tracker finds a body's Rigidbody and colliders, and a shape's collider, through this backend
        _tracker.SetHost(
            [this](const PhysicsBodyHandle handle, Tracker::BodyView &view)
            {
                const BodyData *data = GetBodyData(handle);
                if (!data)
                {
                    return false;
                }
                view.rigidbody = data->rigidbody;
                view.colliders = &data->colliders;
                return true;
            },
            [](const PxShape *shape) { return ColliderOf(shape); });
    }

    PhysXBackend::~PhysXBackend()
    {
        PhysXBackend::Shutdown();
    }

    void PhysXBackend::FailGpu(const std::string &reason)
    {
#if PX_SUPPORT_GPU_PHYSX // the web build (Emscripten) has no CUDA types: PxCudaContextManager stays incomplete there
        if (_cudaContextManager)
        {
            _cudaContextManager->release();
            _cudaContextManager = nullptr;
        }
#endif
        // auto: no usable GPU is not an error; on: the project asked for it, so it is
        const bool required = _gpuMode == GpuMode::On;
        _gpuStatus = {required ? GpuState::Failed : GpuState::Unavailable, "GPU physics unavailable: " + reason};
        Logger::Warn(std::format("physics.gpu={}: {}; using the CPU scene", ToString(_gpuMode), _gpuStatus.detail));
    }

    GpuStatus PhysXBackend::GetParticlesGpuStatus() const
    {
        GpuStatus status = ComposeFeatureGpuStatus(_gpuStatus, _particlesFailure);
#ifndef N2ENGINE_PARTICLES_ENABLED
        if (status.state == GpuState::Ready)
        {
            status = {GpuState::Unavailable, "GPU particles unavailable: the particles module is not in this build"};
        }
#endif
        return status;
    }

    void PhysXBackend::FailParticles(const std::string &reason)
    {
#ifdef N2ENGINE_PARTICLES_ENABLED
        if (_particles)
        {
            // Its systems go; the ParticleSystems that used them see the backend gone and restart on the CPU
            AsPbd(*_particles).ReleaseAll();
        }
#endif
        // auto: no usable GPU particles is not an error; on: the project asked for the GPU, so it is
        // The failure is the particles', not the scene's: _gpuStatus (and so Physics.IsGpuAvailable and the other
        // features) stay as the probe left them
        const bool required = _gpuMode == GpuMode::On;
        _particlesFailure = GpuStatus{required ? GpuState::Failed : GpuState::Unavailable,
                                      "GPU particles unavailable: " + reason};
        Logger::Warn(std::format("physics.gpu={}: {}; particle systems use the CPU backend", ToString(_gpuMode),
                                 _particlesFailure->detail));
    }

    void PhysXBackend::FailSoftBodies(const std::string &reason)
    {
#ifdef N2ENGINE_SOFTBODIES_ENABLED
        if (_softBodies)
        {
            // Its bodies go; the SoftBodies that used them see the backend gone and restart on the CPU
            AsDeformable(*_softBodies).ReleaseAll();
        }
#endif
        // The failure is the soft bodies': _gpuStatus, the particle backend and the Particles row stay as they were
        const bool required = _gpuMode == GpuMode::On;
        _softBodiesFailure = GpuStatus{required ? GpuState::Failed : GpuState::Unavailable,
                                       "GPU soft bodies unavailable: " + reason};
        Logger::Warn(std::format("physics.gpu={}: {}; soft bodies use the CPU backend", ToString(_gpuMode),
                                 _softBodiesFailure->detail));
    }

    void PhysXBackend::PollParticleFailure()
    {
#ifdef N2ENGINE_PARTICLES_ENABLED
        if (_particles && AsPbd(*_particles).HasFailed())
        {
            // The backend logged its own failure; this makes the status say so too (once: the backend is dropped)
            const std::string reason = AsPbd(*_particles).GetFailureReason();
            FailParticles(reason);
            _particles.reset();
        }
#endif
    }

    IParticleBackend *PhysXBackend::GetParticleBackend()
    {
        PollParticleFailure();
        return _particles.get();
    }

    void PhysXBackend::PollSoftBodyFailure()
    {
#ifdef N2ENGINE_SOFTBODIES_ENABLED
        if (_softBodies && AsDeformable(*_softBodies).HasFailed())
        {
            // The backend logged its own failure; this makes the status say so too (once: the backend is dropped)
            const std::string reason = AsDeformable(*_softBodies).GetFailureReason();
            FailSoftBodies(reason);
            _softBodies.reset();
        }
#endif
    }

    ISoftBodyBackend *PhysXBackend::GetSoftBodyBackend()
    {
        PollSoftBodyFailure();
        return _softBodies.get();
    }

    bool PhysXBackend::InstallDeformableDriverForTesting(std::unique_ptr<SoftBodies::IDeformableDriver> driver)
    {
#ifndef N2ENGINE_SOFTBODIES_ENABLED
        // A build without the soft-body module has no backend to put over it
        static_cast<void>(driver);
        return false;
#else
        if (!_scene || _softBodies || !driver)
        {
            return false;
        }
        const std::string device = driver->GetDeviceName();
        _softBodies = std::make_unique<SoftBodies::DeformableSoftBodyBackend>(std::move(driver));
        if (_gpuStatus.state != GpuState::Ready)
        {
            _gpuStatus = {GpuState::Ready, "PhysX GPU: " + device};
        }
        _softBodiesFailure.reset();
        return true;
#endif
    }

    bool PhysXBackend::InstallParticleDriverForTesting(std::unique_ptr<Particles::IPbdDriver> driver)
    {
#ifndef N2ENGINE_PARTICLES_ENABLED
        // A build without the particles module has no backend to put over it
        static_cast<void>(driver);
        return false;
#else
        if (!_scene || _particles || !driver)
        {
            return false;
        }
        const std::string device = driver->GetDeviceName();
        _particles = std::make_unique<Particles::PbdParticleBackend>(std::move(driver));
        _gpuStatus = {GpuState::Ready, "PhysX GPU: " + device};
        _particlesFailure.reset();
        return true;
#endif
    }

    bool PhysXBackend::SceneUsesGpuDynamics() const
    {
        return _scene && _scene->getFlags().isSet(PxSceneFlag::eENABLE_GPU_DYNAMICS);
    }

    bool PhysXBackend::SceneUsesGpuBroadPhase() const
    {
        return _scene && _scene->getBroadPhaseType() == PxBroadPhaseType::eGPU;
    }

    bool PhysXBackend::SceneUsesEnhancedDeterminism() const
    {
        return _scene && _scene->getFlags().isSet(PxSceneFlag::eENABLE_ENHANCED_DETERMINISM);
    }

    unsigned PhysXBackend::DispatcherWorkerCount() const
    {
        return _dispatcher ? _dispatcher->getWorkerCount() : 0u;
    }

    bool PhysXBackend::ProbeGpu()
    {
        if (_deterministic && _gpuMode != GpuMode::Off)
        {
            // PxSceneFlag::eENABLE_ENHANCED_DETERMINISM is not supported on GPU, so the request that was made
            // explicitly (physics.deterministic) wins: no CUDA call, the CPU scene
            _gpuStatus = {GpuState::Disabled, "physics.deterministic is on and GPU dynamics does not support enhanced "
                                              "determinism (the CPU scene)"};
            Logger::Warn(std::format("physics.gpu={} with physics.deterministic: {}", ToString(_gpuMode),
                                     _gpuStatus.detail));
            return false;
        }
        if (_gpuMode == GpuMode::Off)
        {
            _gpuStatus = {GpuState::Disabled, "physics.gpu is off (the CPU scene)"};
            return false;
        }
#if N2ENGINE_PHYSX_GPU_PROBE
        const int ordinal = PxGetSuggestedCudaDeviceOrdinal(_errorCallback);
        if (ordinal < 0)
        {
            FailGpu("no CUDA-capable NVIDIA GPU or driver found");
            return false;
        }
        PxCudaContextManagerDesc desc;
        desc.deviceOrdinal = ordinal;
        _cudaContextManager = PxCreateCudaContextManager(*_foundation, desc);
        if (!_cudaContextManager || !_cudaContextManager->contextIsValid())
        {
            FailGpu("the CUDA context could not be created (is PhysXGpu_64.dll next to the executable?)");
            return false;
        }
        const char *deviceName = _cudaContextManager->getDeviceName();
        _gpuStatus = {GpuState::Ready,
                      std::format("PhysX GPU: {} (CUDA device {})", deviceName ? deviceName : "unknown", ordinal)};
        return true;
#else
        // No GPU library in this build (Linux): never touch CUDA. Not a failure even for "on".
        _gpuStatus = {GpuState::Unavailable, "GPU physics unavailable: this build has no PhysX GPU library (CPU-only)"};
        Logger::Warn(std::format("physics.gpu={}: {}; using the CPU scene", ToString(_gpuMode), _gpuStatus.detail));
        return false;
#endif
    }

    bool PhysXBackend::Initialize()
    {
        Logger::Info("Initializing PhysX Backend...");
        _gpuStatus = {GpuState::Disabled, "physics.gpu is off (the CPU scene)"};
        _particlesFailure.reset();
        _softBodiesFailure.reset();

        // 1. Create foundation. The allocator and error callback are members so they outlive the
        // foundation: as function-local statics they were destroyed at exit before the backend released it.
        _foundation = PxCreateFoundation(PX_PHYSICS_VERSION, _allocator, _errorCallback);
        if (!_foundation)
        {
            Logger::Error("PxCreateFoundation failed!");
            return false;
        }

        // 2. Create PVD (PhysX Visual Debugger) - optional, Windows Debug builds only (PhysXBackend.hpp)
#if N2ENGINE_PHYSX_HAS_PVD
        _pvd = PxCreatePvd(*_foundation);
        if (_pvd)
        {
            if (PxPvdTransport *transport = PxDefaultPvdSocketTransportCreate("127.0.0.1", 5425, 10))
            {
                if (_pvd->connect(*transport, PvdInstrumentation()))
                {
                    Logger::Info("PhysX Visual Debugger connected");
                }
            }
        }
#else
        Logger::Info("PhysX Visual Debugger not used (Windows Debug builds only)");
        physx::PxPvd *_pvd = nullptr; // Local variable for compatibility
#endif
        // 3. Create physics SDK
        PxTolerancesScale scale;
        _physics = PxCreatePhysics(PX_PHYSICS_VERSION, *_foundation, scale, true, _pvd);
        if (!_physics)
        {
            Logger::Error("PxCreatePhysics failed!");
            Shutdown();
            return false;
        }

        // 4. Create default material
        _defaultMaterial = _physics->createMaterial(0.5f, 0.5f, 0.6f);

        // 5. Create scene. With physics.gpu off (the default) nothing GPU-related is touched; otherwise the scene
        // is the GPU scene when the probe works and today's CPU scene when it does not.
        // physics.deterministic: no worker threads, so every task runs on the thread that calls simulate()
#ifdef N2ENGINE_SINGLE_THREADED
        // The single-threaded web build has no threads to start (no pthreads, no SharedArrayBuffer): the dispatcher
        // always has 0 workers, whatever SetWorkerThreadsForTesting or physics.deterministic ask for, so every task
        // runs on the thread that calls simulate()
        const unsigned workerThreads = 0u;
#else
        const unsigned workerThreads = _workerThreadsOverride.value_or(_deterministic ? 0u : 4u);
#endif
        _dispatcher = PxDefaultCpuDispatcherCreate(workerThreads);

        const auto createScene = [this](const bool gpu) -> PxScene *
        {
            PxSceneDesc sceneDesc(_physics->getTolerancesScale());
            sceneDesc.gravity = PxVec3(0.0f, -9.81f, 0.0f);

            sceneDesc.cpuDispatcher = _dispatcher;
            sceneDesc.filterShader = CollisionEventFilterShader;

            // Set this backend as the simulation event callback
            sceneDesc.simulationEventCallback = this;

            // PhysX 5 performance flags
            sceneDesc.flags |= PxSceneFlag::eENABLE_PCM;
            sceneDesc.flags |= PxSceneFlag::eENABLE_STABILIZATION;
            if (_deterministic && !gpu)
            {
                // Results independent of additional, non-interacting actors (PxSceneDesc.h); needs a consistent
                // insertion order in a new scene, costs performance, not supported on GPU
                sceneDesc.flags |= PxSceneFlag::eENABLE_ENHANCED_DETERMINISM;
            }

            if (gpu)
            {
                // GPU dynamics is a whole-scene switch (all rigid bodies move to the GPU pipeline) and cannot be
                // changed after creation
                sceneDesc.cudaContextManager = _cudaContextManager;
                sceneDesc.flags |= PxSceneFlag::eENABLE_GPU_DYNAMICS;
                sceneDesc.broadPhaseType = PxBroadPhaseType::eGPU;
            }
            return _physics->createScene(sceneDesc);
        };

        const bool gpuProbed = ProbeGpu();
        _scene = createScene(gpuProbed);
        if (_scene && gpuProbed && !_scene->getFlags().isSet(PxSceneFlag::eENABLE_GPU_DYNAMICS))
        {
            // PhysX fell back to software on its own: report that rather than a GPU scene that is not one
            _scene->release();
            _scene = nullptr;
            FailGpu("PhysX did not keep GPU dynamics for the scene");
        }
        else if (!_scene && gpuProbed)
        {
            FailGpu("the GPU scene could not be created");
        }
        if (!_scene && gpuProbed)
        {
            _scene = createScene(false);
        }
        if (!_scene)
        {
            Logger::Error("PxCreateScene failed!");
            Shutdown();
            return false;
        }

#if N2ENGINE_PHYSX_GPU_PROBE
        // A GPU scene can simulate PBD particles: the backend over the real driver, which makes no CUDA call until
        // the first particle system is created
        if (_gpuStatus.state == GpuState::Ready && _cudaContextManager &&
            _scene->getFlags().isSet(PxSceneFlag::eENABLE_GPU_DYNAMICS))
        {
            // Each only in a build with its module (N2ENGINE_USE_PARTICLES, N2ENGINE_USE_SOFTBODIES)
#ifdef N2ENGINE_PARTICLES_ENABLED
            _particles = std::make_unique<Particles::PbdParticleBackend>(
                std::make_unique<PhysXPbdDriver>(*_physics, *_scene, *_cudaContextManager));
#endif
#ifdef N2ENGINE_SOFTBODIES_ENABLED
            // ... and deformable volumes (soft bodies): the same condition, a driver that makes no CUDA call until
            // the first body is created
            _softBodies = std::make_unique<SoftBodies::DeformableSoftBodyBackend>(
                std::make_unique<PhysXDeformableDriver>(*_physics, *_scene, *_cudaContextManager));
#endif
        }
#endif

        // Setup PVD scene
        if (_pvd)
        {
            if (PxPvdSceneClient *pvdClient = _scene->getScenePvdClient())
            {
                pvdClient->setScenePvdFlag(PxPvdSceneFlag::eTRANSMIT_CONSTRAINTS, true);
                pvdClient->setScenePvdFlag(PxPvdSceneFlag::eTRANSMIT_CONTACTS, true);
                pvdClient->setScenePvdFlag(PxPvdSceneFlag::eTRANSMIT_SCENEQUERIES, true);
            }
        }

        Logger::Info("PhysX initialized successfully!");
        return true;
    }

    void PhysXBackend::Update(const float deltaTime)
    {
        if (!_scene)
        {
            return;
        }

        // Shapes re-filtered since the last step have their reports settled once this step is done
        _refiltering.swap(_pendingRefilter);
        _pendingRefilter.clear();
        // A deferred "lost" is settled by this step's reports for its shapes, so hold those back too
        for (const RefilterReport &deferred : _deferredLost)
        {
            _refiltering.insert(deferred.onA);
            _refiltering.insert(deferred.onB);
        }

        _scene->simulate(deltaTime);
        _scene->fetchResults(true);
#ifdef N2ENGINE_PARTICLES_ENABLED
        if (_particles)
        {
            // Synchronise the PBD solver's stream before touching its buffers (as every PhysX PBD snippet does)
            _scene->fetchResultsParticleSystem();
            // The scene stepped the PBD particles: read them back, age them, drop the dead
            AsPbd(*_particles).OnSceneStepped(deltaTime);
            PollParticleFailure();
        }
#endif
#ifdef N2ENGINE_SOFTBODIES_ENABLED
        if (_softBodies)
        {
            // The scene stepped the deformable volumes: read their positions back (once per step)
            AsDeformable(*_softBodies).OnSceneStepped(deltaTime);
            PollSoftBodyFailure();
        }
#endif

        if (!_refiltering.empty())
        {
            ReconcileRefilteredPairs();
            _refiltering.clear();
        }
    }

    void PhysXBackend::Shutdown()
    {
        Logger::Info("Shutting down PhysX...");

        // Joints first: a joint must be gone before its actors
        for (const auto &joint : _joints)
        {
            if (joint.active && joint.joint)
            {
                joint.joint->release();
            }
        }
        _joints.clear();

        for (const auto& bodyData : _bodies)
        {
            if (bodyData.active && bodyData.actor)
            {
                if (bodyData.actor->userData)
                {
                    delete static_cast<PhysicsBodyHandle*>(bodyData.actor->userData);
                    bodyData.actor->userData = nullptr;
                }

                bodyData.actor->release();
            }
        }
        _bodies.clear();
        _freeList.clear();

        _colliderShapes.clear();

        for (const auto& material : _materialCache | std::views::values)
        {
            material->release();
        }
        _materialCache.clear();

        _tracker.Clear();

        for (const auto& report : _refilterReports)
        {
            delete report.data;
        }
        _refilterReports.clear();
        for (const auto& deferred : _deferredLost)
        {
            delete deferred.data;
        }
        _deferredLost.clear();
        _pendingRefilter.clear();
        _refiltering.clear();

        // The soft bodies (deformable volume actors) and the particle systems are actors of the scene and own GPU
        // memory: they go before the scene and the CUDA context
        _softBodies.reset();
        _particles.reset();

        if (_scene)
            _scene->release();
        if (_dispatcher)
            _dispatcher->release();
        if (_defaultMaterial)
            _defaultMaterial->release();
        if (_physics)
            _physics->release();
#if PX_SUPPORT_GPU_PHYSX // the web build (Emscripten) has no CUDA types: PxCudaContextManager stays incomplete there
        if (_cudaContextManager)
        {
            _cudaContextManager->release();
            _cudaContextManager = nullptr;
        }
#endif

#if N2ENGINE_PHYSX_HAS_PVD
        if (_pvd)
        {
            _pvd->release();
            _pvd = nullptr;
        }
#endif

        if (_foundation)
            _foundation->release();

        _scene = nullptr;
        _dispatcher = nullptr;
        _defaultMaterial = nullptr;
        _physics = nullptr;
        _foundation = nullptr;
    }

    // ========== Deferred Scene Modifications ==========

    void PhysXBackend::SetGravity(const Math::Vector3 &gravity)
    {
        _pendingChanges[ChangeType::SetGravity] = [this, gravity]()
        {
            _scene->setGravity(PxVec3(gravity.x, gravity.y, gravity.z));
            _currentGravity = gravity;
            Logger::Info(std::format("Gravity applied: ({}, {}, {})", gravity.x, gravity.y, gravity.z));
        };
    }

    Math::Vector3 PhysXBackend::GetGravity() const
    {
        return _currentGravity;
    }

    void PhysXBackend::ApplyPendingChanges()
    {
        for (auto &action : _pendingChanges | std::views::values)
        {
            action();
        }
        _pendingChanges.clear();
    }

    // ========== Handle Management ==========

    PhysicsBodyHandle PhysXBackend::AllocateHandle()
    {
        PhysicsBodyHandle handle;

        if (!_freeList.empty())
        {
            handle.index = _freeList.back();
            _freeList.pop_back();
            _bodies[handle.index].generation++;
        }
        else
        {
            handle.index = static_cast<uint32_t>(_bodies.size());
            _bodies.emplace_back();
        }

        handle.generation = _bodies[handle.index].generation;
        _bodies[handle.index].active = true;

        return handle;
    }

    PhysXBackend::BodyData* PhysXBackend::GetBodyData(PhysicsBodyHandle handle)
    {
        if (handle.index >= _bodies.size())
            return nullptr;

        BodyData &data = _bodies[handle.index];

        if (!data.active || data.generation != handle.generation)
            return nullptr;

        return &data;
    }

    const PhysXBackend::BodyData* PhysXBackend::GetBodyData(PhysicsBodyHandle handle) const
    {
        if (handle.index >= _bodies.size())
            return nullptr;

        const BodyData &data = _bodies[handle.index];

        if (!data.active || data.generation != handle.generation)
            return nullptr;

        return &data;
    }

    // ========== Body Creation ==========

    PhysicsBodyHandle PhysXBackend::CreateDynamicBody(const Math::Vector3 &position, const Math::Quaternion &rotation,
                                                      float mass, Rigidbody *rigidbody, bool isKinematic)
    {
        const PxTransform transform(
            PxVec3(position.x, position.y, position.z),
            PxQuat(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()));

        PxRigidDynamic *body = _physics->createRigidDynamic(transform);
        if (!body)
        {
            Logger::Error("Failed to create dynamic body");
            return INVALID_PHYSICS_HANDLE;
        }
        body->setRigidBodyFlag(PxRigidBodyFlag::eKINEMATIC, isKinematic);

        const PhysicsBodyHandle handle = AllocateHandle();
        BodyData *data = GetBodyData(handle);
        data->actor = body;
        data->rigidbody = rigidbody;
        data->mass = SanitizedMass(mass);

        body->userData = new PhysicsBodyHandle(handle);

        // No shapes yet, so this gives the fallback; colliders attaching later derive the real inertia
        // and centre of mass
        UpdateMassProperties(handle);

        _scene->addActor(*body);

        return handle;
    }

    PhysicsBodyHandle PhysXBackend::CreateStaticBody(const Math::Vector3 &position, const Math::Quaternion &rotation,
                                                     Rigidbody *rigidbody)
    {
        const PxTransform transform(PxVec3(position.x, position.y, position.z),
                                    PxQuat(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()));
        PxRigidStatic *body = _physics->createRigidStatic(transform);

        if (!body)
        {
            Logger::Error("Failed to create static body");
            return INVALID_PHYSICS_HANDLE;
        }

        const PhysicsBodyHandle handle = AllocateHandle();
        BodyData *data = GetBodyData(handle);
        data->actor = body;
        data->rigidbody = rigidbody;

        body->userData = new PhysicsBodyHandle(handle);

        _scene->addActor(*body);

        return handle;
    }

    void PhysXBackend::DestroyBody(PhysicsBodyHandle handle)
    {
        BodyData *data = GetBodyData(handle);
        if (!data)
            return;

        ReleaseJointsOf(handle); // a joint cannot outlive either of its bodies

        if (data->actor)
        {
            if (data->actor->userData)
            {
                delete static_cast<PhysicsBodyHandle*>(data->actor->userData);
                data->actor->userData = nullptr;
            }

            // Its shapes are freed with it; a later shape at the same address mustn't look re-filtered
            for (ICollider *collider : data->colliders)
            {
                if (const auto shapes = _colliderShapes.find(collider); shapes != _colliderShapes.end())
                {
                    for (const PxShape *shape : shapes->second)
                    {
                        _pendingRefilter.erase(shape);
                        DropDeferred(shape);
                    }
                }
            }

            data->actor->release();
            data->actor = nullptr;
        }

        // Releasing the actor released its shapes; forget them so no collider keeps a freed PxShape*
        for (ICollider *collider : data->colliders)
        {
            _colliderShapes.erase(collider);
        }
        ForgetPairsWithBody(handle, true);

        data->active = false;
        data->rigidbody = nullptr;
        data->colliders.clear();
        _freeList.push_back(handle.index);
    }

    void PhysXBackend::SetBodyEnabled(const PhysicsBodyHandle handle, const bool enabled)
    {
        const BodyData *data = GetBodyData(handle);
        if (!data || !data->actor || !_scene)
        {
            return;
        }

        if (const bool inScene = data->actor->getScene() != nullptr; inScene == enabled)
        {
            return;
        }

        if (!enabled)
        {
            // Out of the scene it neither simulates nor shows up in queries. PhysX reports its lost
            // touches as removed-actor pairs, which the callbacks skip, so end them here.
            ForgetPairsWithBody(handle, false);
            _scene->removeActor(*data->actor);
            return;
        }

        // Back where its GameObject is now: it may have been moved while it was out
        if (const GameObject *owner = GetBodyOwner(handle))
        {
            if (const Positionable *positionable = owner->GetPositionable())
            {
                const Math::Vector3 position = positionable->GetPosition();
                const Math::Quaternion rotation = positionable->GetRotation();
                data->actor->setGlobalPose(PxTransform(
                    PxVec3(position.x, position.y, position.z),
                    PxQuat(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW())));
            }
        }
        _scene->addActor(*data->actor);
    }

    // ========== Component Registration ==========

    void PhysXBackend::RegisterCollider(PhysicsBodyHandle handle, ICollider *collider)
    {
        if (BodyData *data = GetBodyData(handle); data && collider)
        {
            // Only add if not already registered
            if (const auto it = std::ranges::find(data->colliders, collider); it == data->colliders.end())
            {
                data->colliders.push_back(collider);
            }
        }
    }

    void PhysXBackend::UnregisterCollider(PhysicsBodyHandle handle, ICollider* collider)
    {
        if (BodyData* data = GetBodyData(handle); data && collider)
        {
            // A removed collider must take its shapes with it; on a shared Rigidbody actor they'd
            // otherwise stay behind as ghost colliders
            // (RemoveColliderShapes also drops those shapes from the touch lists)
            RemoveColliderShapes(handle, collider);
            std::erase(data->colliders, collider);
        }

        // Also when the body is already gone (its actor released these shapes)
        _colliderShapes.erase(collider);
    }

    // ========== Transform Updates (for Transform -> Physics syncing) ==========
    void PhysXBackend::SetBodyTransform(
        PhysicsBodyHandle handle,
        const Math::Vector3 &position,
        const Math::Quaternion &rotation)
    {
        // Validate handle
        if (!handle.IsValid() || handle.index >= _bodies.size())
        {
            return;
        }

        const BodyData &bodyData = _bodies[handle.index];
        if (!bodyData.active || bodyData.generation != handle.generation)
        {
            return;
        }

        PxRigidActor *actor = bodyData.actor;
        // A kinematic target needs a scene; a disabled body takes its pose when it's re-enabled
        if (!actor || !actor->getScene())
        {
            return;
        }
        if (auto *dynamic = actor->is<PxRigidDynamic>())
        {
            // For kinematic bodies, use setKinematicTarget for smooth interpolation
            const PxTransform target(
                PxVec3(position.x, position.y, position.z),
                PxQuat(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()));
            dynamic->setKinematicTarget(target);
        }
    }

    void PhysXBackend::SetStaticBodyTransform(
        const PhysicsBodyHandle handle,
        const Math::Vector3 &position,
        const Math::Quaternion &rotation)
    {
        // Validate handle
        if (!handle.IsValid() || handle.index >= _bodies.size())
        {
            return;
        }

        const BodyData &bodyData = _bodies[handle.index];
        if (!bodyData.active || bodyData.generation != handle.generation)
        {
            return;
        }

        if (PxRigidActor *actor = bodyData.actor; actor->is<PxRigidStatic>())
        {
            // Direct position update for static bodies (expensive - rebuilds broadphase!)
            const PxTransform transform(
                PxVec3(position.x, position.y, position.z),
                PxQuat(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()));
            actor->setGlobalPose(transform);
        }
    }

    bool PhysXBackend::GetBodyState(const PhysicsBodyHandle handle, BodyState &out) const
    {
        const BodyData *data = GetBodyData(handle);
        // A disabled body is out of the scene: it has no simulation state, and PhysX refuses isSleeping there
        if (!data || !data->actor || !data->actor->getScene())
        {
            return false;
        }

        BodyState state;
        const PxTransform pose = data->actor->getGlobalPose();
        state.position = Math::Vector3(pose.p.x, pose.p.y, pose.p.z);
        state.rotation = Math::Quaternion(pose.q.w, pose.q.x, pose.q.y, pose.q.z);
        if (const auto *dynamic = data->actor->is<PxRigidDynamic>())
        {
            state.sleeping = dynamic->isSleeping();
            // A kinematic body is moved by its target, not by velocities: it has none to report
            if (!dynamic->getRigidBodyFlags().isSet(PxRigidBodyFlag::eKINEMATIC))
            {
                const PxVec3 linear = dynamic->getLinearVelocity();
                const PxVec3 angular = dynamic->getAngularVelocity();
                state.linearVelocity = Math::Vector3(linear.x, linear.y, linear.z);
                state.angularVelocity = Math::Vector3(angular.x, angular.y, angular.z);
            }
        }
        out = state;
        return true;
    }

    bool PhysXBackend::SetBodyState(const PhysicsBodyHandle handle, const BodyState &state)
    {
        const BodyData *data = GetBodyData(handle);
        if (!data || !data->actor || !data->actor->getScene())
        {
            return false;
        }

        const auto finite = [](const Math::Vector3 &v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        const float qx = state.rotation.GetX();
        const float qy = state.rotation.GetY();
        const float qz = state.rotation.GetZ();
        const float qw = state.rotation.GetW();
        const float lengthSquared = qx * qx + qy * qy + qz * qz + qw * qw;
        if (!finite(state.position) || !finite(state.linearVelocity) || !finite(state.angularVelocity) ||
            !std::isfinite(lengthSquared) || lengthSquared < 1e-12f)
        {
            return false;
        }
        // PxTransform wants a unit rotation. One that already is (within float rounding, as every rotation read back
        // from PhysX is) is passed on untouched, so reading a state and writing it back does not nudge it.
        const float inverseLength = std::abs(lengthSquared - 1.0f) <= 1e-6f ? 1.0f : 1.0f / std::sqrt(lengthSquared);
        const PxTransform pose(PxVec3(state.position.x, state.position.y, state.position.z),
                               PxQuat(qx * inverseLength, qy * inverseLength, qz * inverseLength, qw * inverseLength));

        PxRigidActor *actor = data->actor;
        if (actor->is<PxRigidStatic>())
        {
            actor->setGlobalPose(pose);
            return true;
        }
        auto *dynamic = actor->is<PxRigidDynamic>();
        if (!dynamic)
        {
            return false;
        }
        if (dynamic->getRigidBodyFlags().isSet(PxRigidBodyFlag::eKINEMATIC))
        {
            dynamic->setKinematicTarget(pose);
            return true;
        }

        // Pose and velocities first, none of them waking the body on its own; then the sleep state decides
        dynamic->setGlobalPose(pose, false);
        dynamic->setLinearVelocity(PxVec3(state.linearVelocity.x, state.linearVelocity.y, state.linearVelocity.z),
                                   false);
        dynamic->setAngularVelocity(PxVec3(state.angularVelocity.x, state.angularVelocity.y, state.angularVelocity.z),
                                    false);
        if (state.sleeping)
        {
            dynamic->putToSleep();
        }
        else
        {
            dynamic->wakeUp();
        }
        return true;
    }

    PxMaterial* PhysXBackend::GetOrCreateMaterial(const PhysicsMaterial &material)
    {
        const MaterialKey key{material.staticFriction, material.dynamicFriction, material.restitution};

        if (const auto it = _materialCache.find(key); it != _materialCache.end())
        {
            return it->second;
        }

        PxMaterial *pxMaterial = _physics->createMaterial(
            material.staticFriction,
            material.dynamicFriction,
            material.restitution);

        if (pxMaterial)
        {
            _materialCache[key] = pxMaterial;
        }

        return pxMaterial;
    }

    void PhysXBackend::AttachColliderShape(
        const PhysicsBodyHandle body,
        ICollider *collider,
        const PxGeometry &geometry,
        const PxTransform &localPose,
        const PhysicsMaterial &material)
    {
        const BodyData *bodyData = GetBodyData(body);
        if (!bodyData || !bodyData->actor)
        {
            return;
        }

        const PxMaterial *pxMaterial = GetOrCreateMaterial(material);
        if (!pxMaterial)
        {
            pxMaterial = _defaultMaterial;
        }

        PxShape *shape = _physics->createShape(geometry, *pxMaterial, true);
        if (!shape)
        {
            Logger::Error("Failed to create collider shape");
            return;
        }
        shape->setLocalPose(localPose);
        // The layer of the collider's own GameObject, also for a collider on a child object
        const int layer = LayerOf(collider);
        shape->setQueryFilterData(LayerQueryData(layer));
        shape->setSimulationFilterData(LayerSimulationData(layer));
        shape->userData = collider; // lets contact and trigger events report which collider touched

        bodyData->actor->attachShape(*shape);

        // Recorded under the collider that asked for it (it used to be filed under whichever
        // collider registered last, so a second collider's shapes were attributed to the wrong one)
        if (collider)
        {
            _colliderShapes[collider].push_back(shape);
        }

        // The actor holds the only reference from here; detachShape frees the shape
        shape->release();

        UpdateMassProperties(body);
    }

    void PhysXBackend::UpdateMassProperties(const PhysicsBodyHandle body)
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor)
        {
            return;
        }

        auto *dynamic = data->actor->is<PxRigidDynamic>();
        if (!dynamic)
        {
            return; // static actors have no mass properties
        }

        // The Rigidbody's mass is authoritative (like Unity); the shapes, at uniform density, only give
        // the inertia tensor and centre of mass. Trigger shapes have no eSIMULATION_SHAPE flag and are
        // skipped (includeNonSimShapes = false), so a sensor doesn't make its body heavier or lopsided.
        bool hasSimulationShape = false;
        for (PxU32 i = 0, count = dynamic->getNbShapes(); i < count && !hasSimulationShape; ++i)
        {
            PxShape *shape = nullptr;
            dynamic->getShapes(&shape, 1, i);
            hasSimulationShape = shape && shape->getFlags().isSet(PxShapeFlag::eSIMULATION_SHAPE);
        }

        if (hasSimulationShape && PxRigidBodyExt::setMassAndUpdateInertia(*dynamic, data->mass, nullptr, false))
        {
            return;
        }

        // Nothing to derive them from. PhysX would keep the mass but use inertia (1,1,1) whatever the
        // mass; instead centre it on the actor and give it the inertia of a unit radius of gyration,
        // so it scales with the mass like a shaped body's does
        dynamic->setMass(data->mass);
        dynamic->setCMassLocalPose(PxTransform(PxIdentity));
        dynamic->setMassSpaceInertiaTensor(PxVec3(data->mass));
    }

    void PhysXBackend::AddSphereCollider(
        const PhysicsBodyHandle body,
        ICollider *collider,
        const float radius,
        const Math::Vector3 &localOffset,
        const PhysicsMaterial &material)
    {
        AttachColliderShape(body, collider, PxSphereGeometry(radius),
                            PxTransform(PxVec3(localOffset.x, localOffset.y, localOffset.z)), material);
    }

    void PhysXBackend::AddBoxCollider(
        const PhysicsBodyHandle body,
        ICollider *collider,
        const Math::Vector3 &halfExtents,
        const Math::Vector3 &localOffset,
        const PhysicsMaterial &material)
    {
        AttachColliderShape(body, collider, PxBoxGeometry(halfExtents.x, halfExtents.y, halfExtents.z),
                            PxTransform(PxVec3(localOffset.x, localOffset.y, localOffset.z)), material);
    }

    void PhysXBackend::AddCapsuleCollider(
        const PhysicsBodyHandle body,
        ICollider *collider,
        const float radius,
        const float height,
        const Math::Vector3 &localOffset,
        const PhysicsMaterial &material)
    {
        const float halfHeight = std::max(0.01f, (height - 2.0f * radius) * 0.5f);
        const PxQuat rotation(PxHalfPi, PxVec3(0, 0, 1)); // PhysX capsules lie along X; ours stand on Y
        AttachColliderShape(body, collider, PxCapsuleGeometry(radius, halfHeight),
                            PxTransform(PxVec3(localOffset.x, localOffset.y, localOffset.z), rotation), material);
    }

    void PhysXBackend::SetIsTrigger(const PhysicsBodyHandle body, ICollider *collider, const bool isTrigger)
    {
        if (!GetBodyData(body))
        {
            return;
        }

        const auto it = _colliderShapes.find(collider);
        if (it == _colliderShapes.end())
        {
            return;
        }

        // Only this collider's shapes: a trigger sphere must not turn the object's solid box into a trigger
        for (PxShape *shape : it->second)
        {
            if (isTrigger)
            {
                shape->setFlag(PxShapeFlag::eSIMULATION_SHAPE, false);
                shape->setFlag(PxShapeFlag::eTRIGGER_SHAPE, true);
            }
            else
            {
                shape->setFlag(PxShapeFlag::eTRIGGER_SHAPE, false);
                shape->setFlag(PxShapeFlag::eSIMULATION_SHAPE, true);
            }
        }

        // Triggers don't contribute mass, so toggling one moves the body's centre of mass and inertia
        UpdateMassProperties(body);
    }

    // ========== Layers ==========

    void PhysXBackend::SetColliderLayer(const PhysicsBodyHandle body, ICollider *collider, const int layer)
    {
        const BodyData *data = GetBodyData(body);
        const auto it = _colliderShapes.find(collider);
        if (!data || !data->actor || it == _colliderShapes.end() || it->second.empty())
        {
            return; // no shapes yet (or disabled): they take the object's layer when they're attached
        }

        for (PxShape *shape : it->second)
        {
            shape->setQueryFilterData(LayerQueryData(layer));
            shape->setSimulationFilterData(LayerSimulationData(layer));
        }
        RefilterShapes(*data->actor, it->second);
    }

    void PhysXBackend::RefreshCollisionMatrix()
    {
        // Only shapes whose row actually changed, grouped by actor for resetFiltering. Bodies are visited
        // by handle index and each body's colliders in attach order (never by the colliders' addresses), so
        // the order resetFiltering is called in is the same for the same create/destroy sequence.
        std::vector<std::pair<PxRigidActor *, std::vector<PxShape *>>> changedByActor;
        for (const BodyData &body : _bodies)
        {
            if (!body.actor)
            {
                continue;
            }
            std::vector<PxShape *> changed;
            for (const ICollider *collider : body.colliders)
            {
                const auto shapes = _colliderShapes.find(const_cast<ICollider *>(collider));
                if (shapes == _colliderShapes.end())
                {
                    continue;
                }
                for (PxShape *shape : shapes->second)
                {
                    PxFilterData filter = shape->getSimulationFilterData();
                    // word0 is the layer's bit, so its index is the layer
                    const uint32_t collidesWith = filter.word0 != 0 ? Layers::CollisionMaskFor(std::countr_zero(filter.word0)) : 0u;
                    if (filter.word1 == collidesWith)
                    {
                        continue;
                    }
                    filter.word1 = collidesWith;
                    shape->setSimulationFilterData(filter);
                    if (shape->getActor() == body.actor)
                    {
                        changed.push_back(shape);
                    }
                }
            }
            if (!changed.empty())
            {
                if (_refilterObserver)
                {
                    _refilterObserver(body.colliders.front()->GetGameObject());
                }
                changedByActor.emplace_back(body.actor, std::move(changed));
            }
        }

        for (auto &[actor, shapes] : changedByActor)
        {
            RefilterShapes(*actor, shapes);
        }
    }

    void PhysXBackend::RefilterShapes(PxRigidActor &actor, const std::vector<PxShape *> &shapes)
    {
        // resetFiltering is invalid for an actor outside the scene (a disabled body); it's filtered
        // afresh, with the new data, when it's added back
        if (!_scene || actor.getScene() != _scene || shapes.empty())
        {
            return;
        }

        // Existing pairs keep their old filtering until this: PhysX reports them lost, then found again
        // if the new data still allows them (see ReconcileRefilteredPairs)
        _scene->resetFiltering(actor, shapes.data(), static_cast<PxU32>(shapes.size()));
        _pendingRefilter.insert(shapes.begin(), shapes.end());

        // resetFiltering wakes only this actor. A sleeping partner (e.g. a ball resting on a floor whose
        // layer changed) would let PhysX re-find the pair only once something woke it, so wake it now.
        const auto isReset = [&shapes](const PxShape *shape) { return std::ranges::find(shapes, shape) != shapes.end(); };
        for (const TouchMap *touches : {&_tracker.collisionTouches, &_tracker.triggerTouches})
        {
            for (const auto &shapePairs : *touches | std::views::values)
            {
                for (const ShapePair &touching : shapePairs)
                {
                    if (isReset(touching.onA))
                    {
                        WakeIfAsleep(touching.onB);
                    }
                    else if (isReset(touching.onB))
                    {
                        WakeIfAsleep(touching.onA);
                    }
                }
            }
        }
    }

    void PhysXBackend::WakeIfAsleep(const PxShape *shape)
    {
        PxRigidActor *actor = shape ? shape->getActor() : nullptr;
        PxRigidDynamic *dynamic = actor ? actor->is<PxRigidDynamic>() : nullptr;
        // wakeUp is invalid for kinematic actors and actors outside a scene
        if (dynamic && dynamic->getScene() && !dynamic->getRigidBodyFlags().isSet(PxRigidBodyFlag::eKINEMATIC) &&
            dynamic->isSleeping())
        {
            dynamic->wakeUp();
        }
    }

    void PhysXBackend::DropDeferred(const PxShape *shape)
    {
        std::erase_if(_deferredLost, [shape](const RefilterReport &deferred)
        {
            if (deferred.onA != shape && deferred.onB != shape)
            {
                return false;
            }
            delete deferred.data;
            return true;
        });
    }

    bool PhysXBackend::IsRefiltering(const PxShape *a, const PxShape *b) const
    {
        return !_refiltering.empty() && (_refiltering.contains(a) || _refiltering.contains(b));
    }

    void PhysXBackend::ReconcileRefilteredPairs()
    {
        std::vector<RefilterReport> reports;
        reports.swap(_refilterReports);

        // Each shape pair ends up as its last report says: a pair reported lost and found again is
        // still touching, so it gets neither Exit nor Enter
        using ShapeKey = std::pair<const PxShape *, const PxShape *>;
        const auto key = [](const RefilterReport &report) -> ShapeKey
        {
            return std::less<>{}(report.onA, report.onB) ? ShapeKey{report.onA, report.onB}
                                                         : ShapeKey{report.onB, report.onA};
        };
        std::map<ShapeKey, size_t> last;
        for (size_t i = 0; i < reports.size(); ++i)
        {
            last[key(reports[i])] = i;
        }

        // "Lost" reports held over from the last step, waiting for a "found"
        std::vector<RefilterReport> previouslyDeferred;
        previouslyDeferred.swap(_deferredLost);
        std::set<ShapeKey> wasDeferred;
        for (const RefilterReport &deferred : previouslyDeferred)
        {
            wasDeferred.insert(key(deferred));
        }

        const auto isTouching = [](const TouchMap &touches, const RefilterReport &report)
        {
            const auto it = touches.find(report.pair);
            if (it == touches.end())
            {
                return false;
            }
            const bool flipped = it->first.bodyA != report.pair.bodyA;
            const PxShape *onA = flipped ? report.onB : report.onA;
            const PxShape *onB = flipped ? report.onA : report.onB;
            return std::ranges::any_of(it->second, [&](const ShapePair &p) { return p.onA == onA && p.onB == onB; });
        };

        for (size_t i = 0; i < reports.size(); ++i)
        {
            RefilterReport &report = reports[i];
            if (last[key(report)] != i)
            {
                delete report.data;
                continue;
            }

            TouchMap &touches = report.trigger ? _tracker.triggerTouches : _tracker.collisionTouches;

            // Lost, but the new filter data still allows the pair: PhysX may report it found again only
            // in the next step (e.g. a partner that was asleep). Wait a step before calling it an Exit.
            if (!report.found && !wasDeferred.contains(key(report)) && isTouching(touches, report) &&
                LayersCollide(report.onA->getSimulationFilterData(), report.onB->getSimulationFilterData()))
            {
                WakeIfAsleep(report.onA);
                WakeIfAsleep(report.onB);
                _deferredLost.push_back(report); // takes report.data
                continue;
            }

            const bool changed = report.found
                                     ? Tracker::AddTouch(touches, report.pair, report.onA, report.onB)
                                     : Tracker::RemoveTouch(touches, report.pair, report.onA, report.onB);
            if (!changed)
            {
                delete report.data; // no change for the body pair (still touching, or other shapes are)
                continue;
            }

            if (report.trigger)
            {
                const TriggerEvent event{report.pair, ColliderOf(report.onA), ColliderOf(report.onB)};
                (report.found ? _tracker.newTriggers : _tracker.endedTriggers).push_back(event);
            }
            else
            {
                (report.found ? _tracker.newCollisions : _tracker.endedCollisions).push_back({report.pair, report.data});
            }
        }

        // A deferred "lost" with no report for its pair in a whole further step was a real end: Exit now.
        // One with a report was settled above ("found": still touching; "lost" again: ended there).
        for (RefilterReport &deferred : previouslyDeferred)
        {
            TouchMap &touches = deferred.trigger ? _tracker.triggerTouches : _tracker.collisionTouches;
            if (last.contains(key(deferred)) || !Tracker::RemoveTouch(touches, deferred.pair, deferred.onA, deferred.onB))
            {
                delete deferred.data;
                continue;
            }
            if (deferred.trigger)
            {
                _tracker.endedTriggers.push_back({deferred.pair, ColliderOf(deferred.onA), ColliderOf(deferred.onB)});
            }
            else
            {
                _tracker.endedCollisions.push_back({deferred.pair, deferred.data});
            }
        }

        // In case PhysX didn't report a touch it no longer allows as lost: end it here, so a pair the
        // matrix now rules out always gets its Exit
        _tracker.EndTouches(
            [this](const CollisionPair &, const ShapePair &shapes)
            {
                return (_refiltering.contains(shapes.onA) || _refiltering.contains(shapes.onB)) &&
                       !LayersCollide(shapes.onA->getSimulationFilterData(), shapes.onB->getSimulationFilterData());
            });
    }

    // ========== Forces and Motion ==========

    void PhysXBackend::AddForce(const PhysicsBodyHandle body, const Math::Vector3 &force)
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor->getScene()) // PhysX rejects forces on a body outside a scene (disabled)
        {
            return;
        }

        if (auto *dynamic = data->actor->is<PxRigidDynamic>())
        {
            dynamic->addForce(PxVec3(force.x, force.y, force.z));
        }
    }

    void PhysXBackend::AddImpulse(PhysicsBodyHandle body, const Math::Vector3 &impulse)
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor->getScene())
        {
            return;
        }

        if (auto *dynamic = data->actor->is<PxRigidDynamic>())
        {
            dynamic->addForce(PxVec3(impulse.x, impulse.y, impulse.z), PxForceMode::eIMPULSE);
        }
    }

    void PhysXBackend::SetVelocity(PhysicsBodyHandle body, const Math::Vector3 &velocity)
    {
        const BodyData *data = GetBodyData(body);
        if (!data)
        {
            return;
        }

        if (auto *dynamic = data->actor->is<PxRigidDynamic>())
        {
            dynamic->setLinearVelocity(PxVec3(velocity.x, velocity.y, velocity.z));
        }
    }

    void PhysXBackend::SetAngularVelocity(PhysicsBodyHandle body, const Math::Vector3 &velocity)
    {
        const BodyData *data = GetBodyData(body);
        if (!data)
        {
            return;
        }

        if (auto *dynamic = data->actor->is<PxRigidDynamic>())
        {
            dynamic->setAngularVelocity(PxVec3(velocity.x, velocity.y, velocity.z));
        }
    }

    // ========== Queries ==========

    Math::Vector3 PhysXBackend::GetPosition(PhysicsBodyHandle body)
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor)
        {
            return Math::Vector3::Zero;
        }

        const PxTransform transform = data->actor->getGlobalPose();
        return {transform.p.x, transform.p.y, transform.p.z};
    }

    Math::Quaternion PhysXBackend::GetRotation(PhysicsBodyHandle body)
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor)
        {
            return Math::Quaternion::Identity;
        }

        const PxTransform transform = data->actor->getGlobalPose();
        return {transform.q.w, transform.q.x, transform.q.y, transform.q.z};
    }

    Math::Vector3 PhysXBackend::GetVelocity(PhysicsBodyHandle body)
    {
        const BodyData *data = GetBodyData(body);
        if (!data)
        {
            return Math::Vector3::Zero;
        }

        if (const PxRigidDynamic *dynamic = data->actor->is<PxRigidDynamic>())
        {
            const PxVec3 vel = dynamic->getLinearVelocity();
            return {vel.x, vel.y, vel.z};
        }

        return Math::Vector3::Zero;
    }

    Math::Vector3 PhysXBackend::GetAngularVelocity(PhysicsBodyHandle body)
    {
        const BodyData *data = GetBodyData(body);
        if (!data)
        {
            return Math::Vector3::Zero;
        }

        if (const PxRigidDynamic *dynamic = data->actor->is<PxRigidDynamic>())
        {
            const PxVec3 vel = dynamic->getAngularVelocity();
            return {vel.x, vel.y, vel.z};
        }

        return Math::Vector3::Zero;
    }

    // ========== Properties ==========

    void PhysXBackend::SetMass(PhysicsBodyHandle body, float mass)
    {
        BodyData *data = GetBodyData(body);
        if (!data)
        {
            return;
        }

        data->mass = SanitizedMass(mass);
        UpdateMassProperties(body);
    }

    float PhysXBackend::GetMass(PhysicsBodyHandle body)
    {
        const BodyData *data = GetBodyData(body);
        if (!data)
        {
            return 0.0f;
        }

        if (const PxRigidDynamic *dynamic = data->actor->is<PxRigidDynamic>())
        {
            return dynamic->getMass();
        }

        return 0.0f;
    }

    Math::Vector3 PhysXBackend::GetInertiaTensor(const PhysicsBodyHandle body) const
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor)
        {
            return Math::Vector3::Zero;
        }

        if (const PxRigidDynamic *dynamic = data->actor->is<PxRigidDynamic>())
        {
            const PxVec3 inertia = dynamic->getMassSpaceInertiaTensor();
            return {inertia.x, inertia.y, inertia.z};
        }

        return Math::Vector3::Zero;
    }

    Math::Vector3 PhysXBackend::GetCenterOfMass(const PhysicsBodyHandle body) const
    {
        const BodyData *data = GetBodyData(body);
        if (!data || !data->actor)
        {
            return Math::Vector3::Zero;
        }

        if (const PxRigidDynamic *dynamic = data->actor->is<PxRigidDynamic>())
        {
            const PxVec3 center = dynamic->getCMassLocalPose().p;
            return {center.x, center.y, center.z};
        }

        return Math::Vector3::Zero;
    }

    std::size_t PhysXBackend::GetShapeCount(const PhysicsBodyHandle body) const
    {
        const BodyData *data = GetBodyData(body);
        return data && data->actor ? static_cast<std::size_t>(data->actor->getNbShapes()) : 0;
    }

    void PhysXBackend::SetGravityEnabled(PhysicsBodyHandle body, bool enabled)
    {
        BodyData *data = GetBodyData(body);
        if (!data)
        {
            return;
        }

        if (auto *dynamic = data->actor->is<PxRigidDynamic>())
        {
            dynamic->setActorFlag(PxActorFlag::eDISABLE_GRAVITY, !enabled);
        }
    }

    // ========== Transform Syncing ==========

    void PhysXBackend::SyncTransforms()
    {
        for (const auto &bodyData : _bodies)
        {
            // A disabled body (out of the scene) didn't move; its object may be moved by script meanwhile
            if (!bodyData.active || !bodyData.actor || !bodyData.rigidbody || !bodyData.actor->getScene())
            {
                continue;
            }

            // Only simulated dynamic bodies. Kinematic bodies are driven by their transform; writing the
            // physics pose back would overwrite a script's move before PhysX consumed it.
            const auto *dynamic = bodyData.actor->is<PxRigidDynamic>();
            if (!dynamic || dynamic->getRigidBodyFlags().isSet(PxRigidBodyFlag::eKINEMATIC))
            {
                continue;
            }

            // Get transform from PhysX
            const PxTransform pxTransform = bodyData.actor->getGlobalPose();

            // Convert to engine types
            Math::Vector3 position(pxTransform.p.x, pxTransform.p.y, pxTransform.p.z);
            Math::Quaternion rotation(pxTransform.q.w, pxTransform.q.x, pxTransform.q.y, pxTransform.q.z);

            // Update GameObject transform
            if (Positionable *positionable = bodyData.rigidbody->GetGameObject().GetPositionable())
            {
                positionable->SetPositionAndRotation(position, rotation);
            }
        }
    }

    // ========== Collision Detection Callbacks ==========

    void PhysXBackend::onContact(
        const PxContactPairHeader &pairHeader,
        const PxContactPair *pairs,
        PxU32 nbPairs)
    {
        // A released actor's pointer is invalid here. Its pairs were already dropped in DestroyBody.
        if (pairHeader.flags & (PxContactPairHeaderFlag::eREMOVED_ACTOR_0 | PxContactPairHeaderFlag::eREMOVED_ACTOR_1))
        {
            return;
        }

        auto *handleA = static_cast<PhysicsBodyHandle*>(pairHeader.actors[0]->userData);
        auto *handleB = static_cast<PhysicsBodyHandle*>(pairHeader.actors[1]->userData);

        if (!handleA || !handleB)
        {
            return;
        }

        for (PxU32 i = 0; i < nbPairs; i++)
        {
            const PxContactPair &cp = pairs[i];

            // A removed shape's pointer is invalid; it was already dropped from the touch lists
            if (cp.flags & (PxContactPairFlag::eREMOVED_SHAPE_0 | PxContactPairFlag::eREMOVED_SHAPE_1))
            {
                continue;
            }

            CollisionPair pair{*handleA, *handleB};

            // Create base collision data
            auto *baseCollisionData = new Collision();

            // Extract contact points from PhysX
            PxContactPairPoint contactPoints[64];
            PxU32 numContacts = cp.extractContacts(contactPoints, 64);

            for (PxU32 j = 0; j < numContacts; j++)
            {
                ContactPoint contact;
                contact.point = Math::Vector3(
                    contactPoints[j].position.x,
                    contactPoints[j].position.y,
                    contactPoints[j].position.z);
                contact.normal = Math::Vector3(
                    contactPoints[j].normal.x,
                    contactPoints[j].normal.y,
                    contactPoints[j].normal.z);
                contact.separation = contactPoints[j].separation;
                contact.normalImpulse = contactPoints[j].impulse.magnitude();

                baseCollisionData->contacts.push_back(contact);
            }

            // Calculate total impulse
            Math::Vector3 totalImpulse = Math::Vector3::Zero;
            for (const auto &contact : baseCollisionData->contacts)
            {
                totalImpulse = totalImpulse + (contact.normal * contact.normalImpulse);
            }
            baseCollisionData->impulse = totalImpulse;

            // Get relative velocity
            auto *dynA = pairHeader.actors[0]->is<PxRigidDynamic>();
            auto *dynB = pairHeader.actors[1]->is<PxRigidDynamic>();

            PxVec3 velA = dynA ? dynA->getLinearVelocity() : PxVec3(0);
            PxVec3 velB = dynB ? dynB->getLinearVelocity() : PxVec3(0);
            PxVec3 relVel = velA - velB;
            baseCollisionData->relativeVelocity = Math::Vector3(relVel.x, relVel.y, relVel.z);

            baseCollisionData->collider = ColliderOf(cp.shapes[0]);      // actors[0] is pair.bodyA
            baseCollisionData->otherCollider = ColliderOf(cp.shapes[1]);

            const bool found = cp.events.isSet(PxPairFlag::eNOTIFY_TOUCH_FOUND);
            if ((found || cp.events.isSet(PxPairFlag::eNOTIFY_TOUCH_LOST)) && IsRefiltering(cp.shapes[0], cp.shapes[1]))
            {
                _refilterReports.push_back({pair, cp.shapes[0], cp.shapes[1], found, false, baseCollisionData});
                continue; // settled after the step
            }

            // Enter on the body pair's first touching shape pair, Exit on its last
            if ((cp.events & PxPairFlag::eNOTIFY_TOUCH_FOUND) &&
                Tracker::AddTouch(_tracker.collisionTouches, pair, cp.shapes[0], cp.shapes[1]))
            {
                _tracker.newCollisions.push_back({pair, baseCollisionData});
            }
            else if ((cp.events & PxPairFlag::eNOTIFY_TOUCH_LOST) &&
                     Tracker::RemoveTouch(_tracker.collisionTouches, pair, cp.shapes[0], cp.shapes[1]))
            {
                _tracker.endedCollisions.push_back({pair, baseCollisionData});
            }
            else
            {
                delete baseCollisionData; // another shape pair of these bodies started/stopped touching
            }
        }
    }

    void PhysXBackend::onTrigger(PxTriggerPair *pairs, const PxU32 count)
    {
        for (PxU32 i = 0; i < count; i++)
        {
            // Removed shapes may belong to released actors (e.g. an object destroyed inside a trigger
            // volume); their pairs were dropped when the body or collider went away
            if (pairs[i].flags & (PxTriggerPairFlag::eREMOVED_SHAPE_TRIGGER | PxTriggerPairFlag::eREMOVED_SHAPE_OTHER))
            {
                continue;
            }

            const auto *triggerHandle = static_cast<PhysicsBodyHandle*>(pairs[i].triggerActor->userData);
            const auto *otherHandle = static_cast<PhysicsBodyHandle*>(pairs[i].otherActor->userData);

            if (!triggerHandle || !otherHandle)
                continue;

            CollisionPair pair{*triggerHandle, *otherHandle};
            const PxShape *triggerShape = pairs[i].triggerShape;
            const PxShape *otherShape = pairs[i].otherShape;
            const TriggerEvent event{pair, ColliderOf(triggerShape), ColliderOf(otherShape)};

            if (IsRefiltering(triggerShape, otherShape))
            {
                const bool found = static_cast<bool>(pairs[i].status & PxPairFlag::eNOTIFY_TOUCH_FOUND);
                _refilterReports.push_back({pair, triggerShape, otherShape, found, true, nullptr});
                continue; // settled after the step
            }

            if ((pairs[i].status & PxPairFlag::eNOTIFY_TOUCH_FOUND) &&
                Tracker::AddTouch(_tracker.triggerTouches, pair, triggerShape, otherShape))
            {
                _tracker.newTriggers.push_back(event);
            }
            else if ((pairs[i].status & PxPairFlag::eNOTIFY_TOUCH_LOST) &&
                     Tracker::RemoveTouch(_tracker.triggerTouches, pair, triggerShape, otherShape))
            {
                _tracker.endedTriggers.push_back(event);
            }
        }
    }

    GameObject *PhysXBackend::GetBodyOwner(const PhysicsBodyHandle handle) const
    {
        const BodyData *data = GetBodyData(handle);
        if (!data)
        {
            return nullptr;
        }
        if (data->rigidbody)
        {
            return &data->rigidbody->GetGameObject();
        }
        if (!data->colliders.empty())
        {
            return &data->colliders.front()->GetGameObject();
        }
        return nullptr;
    }

    void PhysXBackend::ForgetShape(const PxShape *shape)
    {
        // A body pair whose last touching shape pair goes ends now (the tracker): PhysX's touch-lost for the removed
        // shape is skipped, so the other body would otherwise never get Exit, and a re-created shape would fire a
        // second Enter. Both shapes are still alive here (released after this).
        _pendingRefilter.erase(shape);
        DropDeferred(shape);
        _tracker.EndShape(shape);
    }

    ICollider *PhysXBackend::ColliderOf(const PxShape *shape)
    {
        return shape ? static_cast<ICollider *>(shape->userData) : nullptr;
    }

    void PhysXBackend::ForgetPairsWithBody(const PhysicsBodyHandle handle, const bool shapesReleased)
    {
        _tracker.ForgetPairsWithBody(handle, shapesReleased);
    }

    void PhysXBackend::ProcessCollisionCallbacks()
    {
        _tracker.Dispatch();
    }

    void PhysXBackend::RemoveColliderShapes(PhysicsBodyHandle body, ICollider *collider)
    {
        if (!collider)
        {
            return;
        }

        BodyData *bodyData = GetBodyData(body);
        if (!bodyData || !bodyData->actor)
        {
            return;
        }

        const auto it = _colliderShapes.find(collider);
        if (it == _colliderShapes.end())
        {
            return;
        }

        // detachShape drops the actor's reference, which is the only one (AttachColliderShape released
        // its own), so the shape is freed here. The extra release() that used to follow freed it twice.
        for (PxShape *shape : it->second)
        {
            ForgetShape(shape);
            bodyData->actor->detachShape(*shape);
        }

        it->second.clear();
        UpdateMassProperties(body);
    }

    void PhysXBackend::UpdateSphereCollider(
        PhysicsBodyHandle body,
        ICollider *collider,
        float radius,
        const Math::Vector3 &localOffset,
        const PhysicsMaterial &material)
    {
        if (!collider)
        {
            return;
        }

        const auto it = _colliderShapes.find(collider);
        if (it == _colliderShapes.end() || it->second.empty())
        {
            return;
        }

        PxMaterial *pxMaterial = GetOrCreateMaterial(material);
        if (!pxMaterial)
        {
            pxMaterial = _defaultMaterial;
        }

        PxSphereGeometry sphere(radius);
        const PxTransform localPose(PxVec3(localOffset.x, localOffset.y, localOffset.z));

        for (PxShape *shape : it->second)
        {
            shape->setGeometry(sphere);
            shape->setLocalPose(localPose);

            PxMaterial *materials[] = {pxMaterial};
            shape->setMaterials(materials, 1);
        }

        UpdateMassProperties(body); // a new size or offset moves the inertia and centre of mass
    }

    void PhysXBackend::UpdateBoxCollider(
        PhysicsBodyHandle body,
        ICollider *collider,
        const Math::Vector3 &halfExtents,
        const Math::Vector3 &localOffset,
        const PhysicsMaterial &material)
    {
        if (!collider)
            return;

        auto it = _colliderShapes.find(collider);
        if (it == _colliderShapes.end() || it->second.empty())
            return;

        PxMaterial *pxMaterial = GetOrCreateMaterial(material);
        if (!pxMaterial)
            pxMaterial = _defaultMaterial;

        PxBoxGeometry box(halfExtents.x, halfExtents.y, halfExtents.z);
        PxTransform localPose(PxVec3(localOffset.x, localOffset.y, localOffset.z));

        for (PxShape *shape : it->second)
        {
            shape->setGeometry(box);
            shape->setLocalPose(localPose);

            PxMaterial *materials[] = {pxMaterial};
            shape->setMaterials(materials, 1);
        }

        UpdateMassProperties(body);
    }

    void PhysXBackend::UpdateCapsuleCollider(
        PhysicsBodyHandle body,
        ICollider *collider,
        float radius,
        float height,
        const Math::Vector3 &localOffset,
        const PhysicsMaterial &material)
    {
        if (!collider)
            return;

        auto it = _colliderShapes.find(collider);
        if (it == _colliderShapes.end() || it->second.empty())
            return;

        PxMaterial *pxMaterial = GetOrCreateMaterial(material);
        if (!pxMaterial)
            pxMaterial = _defaultMaterial;

        float halfHeight = (height - 2.0f * radius) * 0.5f;
        halfHeight = std::max(0.01f, halfHeight);

        PxCapsuleGeometry capsule(radius, halfHeight);

        PxQuat rotation(PxHalfPi, PxVec3(0, 0, 1));
        PxTransform localPose(PxVec3(localOffset.x, localOffset.y, localOffset.z), rotation);

        for (PxShape *shape : it->second)
        {
            shape->setGeometry(capsule);
            shape->setLocalPose(localPose);

            PxMaterial *materials[] = {pxMaterial};
            shape->setMaterials(materials, 1);
        }

        UpdateMassProperties(body);
    }

    void PhysXBackend::FillRaycastHit(RaycastHit &hit, const PxLocationHit &location,
                                      const PxActorShape &actorShape) const
    {
        hit = RaycastHit{}; // a reused hit must not keep the previous hit's body, rigidbody or collider
        hit.hit = true;
        hit.point = Math::Vector3(location.position.x, location.position.y, location.position.z);
        hit.normal = Math::Vector3(location.normal.x, location.normal.y, location.normal.z);
        hit.distance = location.distance;

        if (actorShape.actor && actorShape.actor->userData)
        {
            const auto *handle = static_cast<PhysicsBodyHandle*>(actorShape.actor->userData);
            hit.bodyHandle = *handle;
            _tracker.DescribeSide(*handle, {}, hit.gameObject, hit.rigidbody);
            // The collider whose shape was hit (not just the body's first), as the contact events report it
            hit.collider = _tracker.LiveCollider(*handle, ColliderOf(actorShape.shape));
        }
    }

    bool PhysXBackend::LocateQueryHit(const PxActorShape &actorShape, PhysicsBodyHandle &handle,
                                      std::size_t &colliderOrder) const
    {
        if (!actorShape.actor || !actorShape.actor->userData)
        {
            return false;
        }
        const PhysicsBodyHandle bodyHandle = *static_cast<const PhysicsBodyHandle *>(actorShape.actor->userData);
        const BodyData *data = GetBodyData(bodyHandle);
        const ICollider *collider = ColliderOf(actorShape.shape);
        if (!data || !collider)
        {
            return false;
        }
        const auto it = std::ranges::find(data->colliders, collider);
        if (it == data->colliders.end())
        {
            return false;
        }
        handle = bodyHandle;
        colliderOrder = static_cast<std::size_t>(it - data->colliders.begin());
        return true;
    }

    bool PhysXBackend::Raycast(
        const Math::Vector3 &origin,
        const Math::Vector3 &direction,
        RaycastHit &hit,
        const float maxDistance,
        const uint32_t layerMask,
        const QueryTriggers triggers)
    {
        hit = RaycastHit{};
        const auto sweep = QueryUtil::ReadSweep(origin, direction, maxDistance);
        // An all-zero query filter turns PhysX's layer test off (it would hit everything); no layers, no hit
        if (!_scene || !sweep || layerMask == 0)
        {
            return false;
        }

        const PxVec3 pxOrigin = ToPx(origin);
        const PxVec3 pxDir = ToPx(sweep->direction);
        const bool ignoreTriggers = triggers == QueryTriggers::Ignore;

        const auto blocking = [&](PxRaycastHit &nearest)
        {
            PxRaycastBuffer buffer;
            PxQueryFilterData filterData;
            filterData.data.word0 = layerMask;
            IgnoreTriggersFilter skipTriggers;
            PxQueryFilterCallback *callback = nullptr;
            if (ignoreTriggers)
            {
                filterData.flags |= PxQueryFlag::ePREFILTER;
                callback = &skipTriggers;
            }
            if (_scene->raycast(pxOrigin, pxDir, sweep->distance, buffer, PxHitFlag::eDEFAULT, filterData, callback) &&
                buffer.hasBlock)
            {
                nearest = buffer.block;
                return true;
            }
            return false;
        };
        const auto touching = [&](const float upTo, bool *full)
        {
            return CollectHits<PxRaycastHit, PxRaycastBuffer>([&](PxRaycastBuffer &buffer)
            {
                PxQueryFilterData filterData;
                filterData.data.word0 = layerMask;
                filterData.flags |= PxQueryFlag::ePREFILTER;
                TouchAllHitsFilter touchAll(ignoreTriggers);
                _scene->raycast(pxOrigin, pxDir, upTo, buffer, PxHitFlag::eDEFAULT, filterData, &touchAll);
            }, full);
        };
        const auto locate = [this](const PxRaycastHit &px, PhysicsBodyHandle &handle, std::size_t &order)
        {
            return LocateQueryHit(px, handle, order);
        };

        LocatedHit<PxRaycastHit> best;
        if (!FindNearest<PxRaycastHit>(blocking, touching, locate, sweep->distance, best))
        {
            return false;
        }
        FillRaycastHit(hit, best.px, best.px);
        if (hit.distance <= 0.0f)
        {
            QueryUtil::MarkStartedInside(hit, origin, sweep->direction);
        }
        return true;
    }

    int PhysXBackend::RaycastAll(
        const Math::Vector3 &origin,
        const Math::Vector3 &direction,
        std::vector<RaycastHit> &hits,
        const float maxDistance,
        const uint32_t layerMask,
        const QueryTriggers triggers)
    {
        hits.clear();

        const auto sweep = QueryUtil::ReadSweep(origin, direction, maxDistance);
        if (!_scene || !sweep || layerMask == 0) // as in Raycast
        {
            return 0;
        }

        const PxVec3 pxOrigin = ToPx(origin);
        const PxVec3 pxDir = ToPx(sweep->direction);
        const bool ignoreTriggers = triggers == QueryTriggers::Ignore;

        // Report every hit as touching; otherwise PhysX keeps only the closest blocking one
        const std::vector<PxRaycastHit> raw = CollectHits<PxRaycastHit, PxRaycastBuffer>([&](PxRaycastBuffer &buffer)
        {
            PxQueryFilterData filterData;
            filterData.data.word0 = layerMask;
            filterData.flags |= PxQueryFlag::ePREFILTER;
            TouchAllHitsFilter touchAll(ignoreTriggers);
            _scene->raycast(pxOrigin, pxDir, sweep->distance, buffer, PxHitFlag::eDEFAULT, filterData, &touchAll);
        });
        std::vector<LocatedHit<PxRaycastHit>> located = LocateHits(
            raw, [this](const PxRaycastHit &px, PhysicsBodyHandle &handle, std::size_t &order)
            { return LocateQueryHit(px, handle, order); });

        std::vector<QueryUtil::HitKey> keys;
        keys.reserve(located.size());
        for (const LocatedHit<PxRaycastHit> &entry : located)
        {
            keys.push_back(KeyOfLocated(entry));
        }
        QueryUtil::SortByPick(located, keys);

        hits.reserve(located.size());
        for (const LocatedHit<PxRaycastHit> &entry : located)
        {
            RaycastHit hit;
            FillRaycastHit(hit, entry.px, entry.px);
            if (hit.distance <= 0.0f)
            {
                QueryUtil::MarkStartedInside(hit, origin, sweep->direction);
            }
            hits.push_back(hit);
        }
        return static_cast<int>(hits.size());
    }

    bool PhysXBackend::SphereCast(
        const Math::Vector3 &origin,
        const float radius,
        const Math::Vector3 &direction,
        RaycastHit &hit,
        const float maxDistance,
        const uint32_t layerMask)
    {
        hit = RaycastHit{};
        const auto sweep = QueryUtil::ReadSweep(origin, direction, maxDistance, QueryRules::kMaxSweepDistance);
        if (!_scene || !sweep || layerMask == 0 || !QueryUtil::IsValidRadius(radius)) // as in Raycast
        {
            return false;
        }

        const PxQueryShape shape = MakeSphereQueryShape(origin, radius);
        LocatedHit<PxSweepHit> best;
        const auto locate = [this](const PxSweepHit &px, PhysicsBodyHandle &handle, std::size_t &order)
        {
            return LocateQueryHit(px, handle, order);
        };
        if (!SweepNearest(*_scene, shape, *sweep, layerMask, false, locate, best))
        {
            return false;
        }
        FillRaycastHit(hit, best.px, best.px);
        if (hit.distance <= 0.0f)
        {
            QueryUtil::MarkStartedInside(hit, origin, sweep->direction);
        }
        return true;
    }

    bool PhysXBackend::CapsuleCast(
        const Math::Vector3 &point0,
        const Math::Vector3 &point1,
        const float radius,
        const Math::Vector3 &direction,
        RaycastHit &hit,
        const float maxDistance,
        const uint32_t layerMask,
        const QueryTriggers triggers)
    {
        hit = RaycastHit{};
        if (!QueryUtil::IsFinite(point0) || !QueryUtil::IsFinite(point1) || !QueryUtil::IsValidRadius(radius))
        {
            return false;
        }
        const QueryUtil::CapsuleFrame frame = QueryUtil::CapsuleFrameOf(point0, point1);
        const auto sweep = QueryUtil::ReadSweep(frame.center, direction, maxDistance, QueryRules::kMaxSweepDistance);
        if (!_scene || !sweep || layerMask == 0)
        {
            return false;
        }

        const PxQueryShape shape = MakeCapsuleQueryShape(frame, radius);
        LocatedHit<PxSweepHit> best;
        const auto locate = [this](const PxSweepHit &px, PhysicsBodyHandle &handle, std::size_t &order)
        {
            return LocateQueryHit(px, handle, order);
        };
        if (!SweepNearest(*_scene, shape, *sweep, layerMask, triggers == QueryTriggers::Ignore, locate, best))
        {
            return false;
        }
        FillRaycastHit(hit, best.px, best.px);
        if (hit.distance <= 0.0f)
        {
            QueryUtil::MarkStartedInside(hit, frame.center, sweep->direction);
        }
        return true;
    }

    int PhysXBackend::Overlap(
        const OverlapShape &query,
        std::vector<OverlapHit> &hits,
        const uint32_t layerMask,
        const QueryTriggers triggers)
    {
        hits.clear();
        if (!_scene || layerMask == 0 || !QueryUtil::IsValidOverlapShape(query))
        {
            return 0;
        }

        PxQueryShape shape;
        switch (query.kind)
        {
        case OverlapShape::Kind::Sphere:
            shape = MakeSphereQueryShape(query.center, query.radius);
            break;
        case OverlapShape::Kind::Box:
            shape = MakeBoxQueryShape(query.center, query.halfExtents, query.rotation);
            break;
        case OverlapShape::Kind::Capsule:
            shape = MakeCapsuleQueryShape(QueryUtil::CapsuleFrameOf(query.point0, query.point1), query.radius);
            break;
        }

        const std::vector<PxOverlapHit> raw = CollectHits<PxOverlapHit, PxOverlapBuffer>([&](PxOverlapBuffer &buffer)
        {
            PxQueryFilterData filterData;
            filterData.data.word0 = layerMask;
            filterData.flags |= PxQueryFlag::ePREFILTER;
            TouchAllHitsFilter touchAll(triggers == QueryTriggers::Ignore);
            _scene->overlap(shape.Geometry(), shape.pose, buffer, filterData, &touchAll);
        });
        std::vector<LocatedHit<PxOverlapHit>> located = LocateHits(
            raw, [this](const PxOverlapHit &px, PhysicsBodyHandle &handle, std::size_t &order)
            { return LocateQueryHit(px, handle, order); });

        // Handle, then collider; a collider is reported once (it can own several PhysX shapes)
        std::ranges::sort(located, [](const LocatedHit<PxOverlapHit> &a, const LocatedHit<PxOverlapHit> &b)
        {
            return std::tie(a.handle.index, a.handle.generation, a.colliderOrder) <
                   std::tie(b.handle.index, b.handle.generation, b.colliderOrder);
        });
        for (std::size_t i = 0; i < located.size(); ++i)
        {
            if (i > 0 && located[i].handle == located[i - 1].handle &&
                located[i].colliderOrder == located[i - 1].colliderOrder)
            {
                continue;
            }
            OverlapHit hit;
            hit.bodyHandle = located[i].handle;
            _tracker.DescribeSide(hit.bodyHandle, {}, hit.gameObject, hit.rigidbody);
            hit.collider = _tracker.LiveCollider(hit.bodyHandle, ColliderOf(located[i].px.shape));
            hits.push_back(hit);
        }
        return static_cast<int>(hits.size());
    }

    std::optional<PhysicsStats> PhysXBackend::GetStats() const
    {
        if (_scene == nullptr)
        {
            return std::nullopt;
        }
        PhysicsStats stats;
        stats.staticBodies = _scene->getNbActors(PxActorTypeFlags(PxActorTypeFlag::eRIGID_STATIC));
        stats.bodies = stats.staticBodies + _scene->getNbActors(PxActorTypeFlags(PxActorTypeFlag::eRIGID_DYNAMIC));
        // As of the last simulate (zeros before the first): the statistics are gathered by the step itself
        PxSimulationStatistics simulation;
        _scene->getSimulationStatistics(simulation);
        stats.activeBodies = simulation.nbActiveDynamicBodies + simulation.nbActiveKinematicBodies;
        return stats;
    }

    // ========== Joints ==========

    namespace
    {
        constexpr float kPxPi = 3.14159265358979323846f;

        bool FiniteVec(const Math::Vector3 &v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        // The rotation that takes the joint frame's X axis (the axis of a PhysX hinge or slider) onto `axis`
        PxQuat RotationFromX(const PxVec3 &axis)
        {
            const float d = axis.x; // dot with (1,0,0)
            if (d < -0.9999f)
            {
                return PxQuat(kPxPi, PxVec3(0.0f, 1.0f, 0.0f));
            }
            // cross((1,0,0), axis) = (0, -axis.z, axis.y)
            return PxQuat(0.0f, -axis.z, axis.y, 1.0f + d).getNormalized();
        }

        void WakeBody(PxRigidActor *actor)
        {
            if (!actor || !actor->getScene())
            {
                return;
            }
            if (auto *dynamic = actor->is<PxRigidDynamic>();
                dynamic && !(dynamic->getRigidBodyFlags() & PxRigidBodyFlag::eKINEMATIC))
            {
                dynamic->wakeUp();
            }
        }
    }

    const PhysXBackend::JointData *PhysXBackend::GetJointData(const PhysicsJointHandle handle) const
    {
        if (handle.index >= _joints.size())
        {
            return nullptr;
        }
        const JointData &data = _joints[handle.index];
        return data.active && data.generation == handle.generation ? &data : nullptr;
    }

    void PhysXBackend::WakeJointBodies(const JointData &data)
    {
        for (const PhysicsBodyHandle handle : {data.bodyA, data.bodyB})
        {
            if (handle.IsValid())
            {
                if (const BodyData *body = GetBodyData(handle))
                {
                    WakeBody(body->actor);
                }
            }
        }
    }

    void PhysXBackend::ReleaseJoint(JointData &data)
    {
        if (data.joint)
        {
            data.joint->release();
        }
        WakeJointBodies(data);
        const uint32_t nextGeneration = data.generation + 1;
        data = JointData{};
        data.generation = nextGeneration; // a handle to this slot's old joint no longer matches
    }

    void PhysXBackend::ReleaseJointsOf(const PhysicsBodyHandle handle)
    {
        for (JointData &joint : _joints)
        {
            if (joint.active && (joint.bodyA == handle || joint.bodyB == handle))
            {
                ReleaseJoint(joint);
            }
        }
    }

    void PhysXBackend::ApplyJointSettings(const JointData &data, const JointDesc &desc) const
    {
        PxJoint *joint = data.joint;
        // Off by default in PhysX too, but said outright
        joint->setConstraintFlag(PxConstraintFlag::eCOLLISION_ENABLED, desc.collideConnected);
        const PxTolerancesScale scale = _physics->getTolerancesScale();
        // PhysX wants lower < upper; a range of nothing becomes a tiny one
        constexpr float kMinRange = 1e-4f;
        switch (data.type)
        {
        case JointType::Hinge:
        {
            auto *hinge = static_cast<PxRevoluteJoint *>(joint);
            // The range contains the angle it was made at (0), within [-pi, pi]
            const float low = desc.useLimits ? std::clamp(desc.limitMin, -kPxPi, 0.0f) : -kPxPi;
            float high = desc.useLimits ? std::clamp(desc.limitMax, 0.0f, kPxPi) : kPxPi;
            high = std::max(high, low + kMinRange);
            const bool limited = desc.useLimits && !(low <= -kPxPi && high >= kPxPi);
            if (limited)
            {
                hinge->setLimit(PxJointAngularLimitPair(low, high));
            }
            hinge->setRevoluteJointFlag(PxRevoluteJointFlag::eLIMIT_ENABLED, limited);
            break;
        }
        case JointType::Slider:
        {
            auto *slider = static_cast<PxPrismaticJoint *>(joint);
            // The range contains the position it was made at (0)
            const float low = desc.useLimits ? std::min(desc.limitMin, 0.0f) : 0.0f;
            float high = desc.useLimits ? std::max(desc.limitMax, 0.0f) : 0.0f;
            high = std::max(high, low + kMinRange);
            if (desc.useLimits)
            {
                slider->setLimit(PxJointLinearLimitPair(scale, low, high));
            }
            slider->setPrismaticJointFlag(PxPrismaticJointFlag::eLIMIT_ENABLED, desc.useLimits);
            break;
        }
        case JointType::Distance:
        {
            auto *distance = static_cast<PxDistanceJoint *>(joint);
            float low = data.restDistance;
            float high = data.restDistance;
            if (desc.useLimits)
            {
                low = std::max(0.0f, desc.limitMin);
                high = std::max(low, desc.limitMax);
            }
            // Set in an order that keeps min <= max at every step
            distance->setMinDistance(0.0f);
            distance->setMaxDistance(high);
            distance->setMinDistance(low);
            distance->setDistanceJointFlag(PxDistanceJointFlag::eMIN_DISTANCE_ENABLED, low > 0.0f);
            distance->setDistanceJointFlag(PxDistanceJointFlag::eMAX_DISTANCE_ENABLED, true);
            distance->setDistanceJointFlag(PxDistanceJointFlag::eSPRING_ENABLED, false);
            break;
        }
        case JointType::Fixed:
        case JointType::Ball:
            break;
        }
    }

    PhysicsJointHandle PhysXBackend::CreateJoint(const JointDesc &desc)
    {
        if (!_scene || !_physics)
        {
            Logger::Warn("PhysX: a joint was created before the backend was initialized; ignored");
            return INVALID_PHYSICS_JOINT_HANDLE;
        }
        const BodyData *bodyA = GetBodyData(desc.bodyA);
        if (!bodyA || !bodyA->actor)
        {
            Logger::Warn("PhysX: a joint needs a live body A; ignored");
            return INVALID_PHYSICS_JOINT_HANDLE;
        }
        const BodyData *bodyB = nullptr;
        if (desc.bodyB.IsValid())
        {
            bodyB = GetBodyData(desc.bodyB);
            if (!bodyB || !bodyB->actor || desc.bodyB == desc.bodyA)
            {
                Logger::Warn("PhysX: a joint's body B must be a live body other than body A; ignored");
                return INVALID_PHYSICS_JOINT_HANDLE;
            }
        }
        if (!FiniteVec(desc.anchorA) || !FiniteVec(desc.anchorB) || !FiniteVec(desc.axis) ||
            !std::isfinite(desc.limitMin) || !std::isfinite(desc.limitMax))
        {
            Logger::Warn("PhysX: a joint has a non-finite anchor, axis or limit; ignored");
            return INVALID_PHYSICS_JOINT_HANDLE;
        }
        const bool needsAxis = desc.type == JointType::Hinge || desc.type == JointType::Slider;
        if (needsAxis && desc.axis.x * desc.axis.x + desc.axis.y * desc.axis.y + desc.axis.z * desc.axis.z < 1e-12f)
        {
            Logger::Warn("PhysX: a hinge or slider joint needs a non-zero axis; ignored");
            return INVALID_PHYSICS_JOINT_HANDLE;
        }

        // The frames are built from the bodies' poses now (what they are then is the joint's zero). Frame 0 sits at
        // anchorA of body A with its X axis (the hinge or slider axis) along the axis. Frame 1 is the same frame in
        // the world (so the angle and the slider position start at 0), seen from body B, or the world.
        PxRigidActor *actorA = bodyA->actor;
        PxRigidActor *actorB = bodyB ? bodyB->actor : nullptr;
        const PxTransform poseA = actorA->getGlobalPose();
        const PxTransform poseB = actorB ? actorB->getGlobalPose() : PxTransform(PxIdentity);
        const PxVec3 axis = needsAxis ? ToPx(desc.axis).getNormalized() : PxVec3(1.0f, 0.0f, 0.0f);
        const PxTransform local0(ToPx(desc.anchorA), RotationFromX(axis));
        const PxVec3 point1 = poseA.transform(local0.p);
        const PxVec3 point2 = actorB ? poseB.transform(ToPx(desc.anchorB)) : ToPx(desc.anchorB);
        const float restDistance = (point2 - point1).magnitude();
        const PxTransform frameInWorld(point2, (poseA * local0).q);
        const PxTransform local1 = actorB ? poseB.transformInv(frameInWorld) : frameInWorld;

        PxJoint *joint = nullptr;
        switch (desc.type)
        {
        case JointType::Fixed:
            joint = PxFixedJointCreate(*_physics, actorA, local0, actorB, local1);
            break;
        case JointType::Hinge:
            joint = PxRevoluteJointCreate(*_physics, actorA, local0, actorB, local1);
            break;
        case JointType::Ball:
            joint = PxSphericalJointCreate(*_physics, actorA, local0, actorB, local1);
            break;
        case JointType::Slider:
            joint = PxPrismaticJointCreate(*_physics, actorA, local0, actorB, local1);
            break;
        case JointType::Distance:
            joint = PxDistanceJointCreate(*_physics, actorA, local0, actorB, local1);
            break;
        }
        if (!joint)
        {
            Logger::Warn("PhysX: a joint could not be created; ignored");
            return INVALID_PHYSICS_JOINT_HANDLE;
        }

        // The lowest free slot, like the Jolt backend
        uint32_t slot = 0;
        while (slot < _joints.size() && _joints[slot].active)
        {
            ++slot;
        }
        if (slot == _joints.size())
        {
            _joints.emplace_back();
        }
        JointData &data = _joints[slot];
        data.active = true;
        data.joint = joint;
        data.type = desc.type;
        data.bodyA = desc.bodyA;
        data.bodyB = desc.bodyB;
        data.restDistance = restDistance;
        ApplyJointSettings(data, desc);
        WakeJointBodies(data);

        PhysicsJointHandle handle;
        handle.index = slot;
        handle.generation = data.generation;
        return handle;
    }

    void PhysXBackend::DestroyJoint(const PhysicsJointHandle joint)
    {
        if (!GetJointData(joint))
        {
            return;
        }
        ReleaseJoint(_joints[joint.index]);
    }

    bool PhysXBackend::ConfigureJoint(const PhysicsJointHandle joint, const JointDesc &desc)
    {
        if (!GetJointData(joint))
        {
            return false;
        }
        JointData &data = _joints[joint.index];
        if (desc.type != data.type || !std::isfinite(desc.limitMin) || !std::isfinite(desc.limitMax))
        {
            return false;
        }
        ApplyJointSettings(data, desc);
        WakeJointBodies(data);
        return true;
    }

    bool PhysXBackend::IsJointValid(const PhysicsJointHandle joint) const
    {
        return GetJointData(joint) != nullptr;
    }

    bool PhysXBackend::JointHolds(const PhysicsJointHandle joint, const PhysicsBodyHandle bodyA,
                                  const PhysicsBodyHandle bodyB) const
    {
        const JointData *data = GetJointData(joint);
        return data != nullptr && data->bodyA == bodyA && data->bodyB == bodyB;
    }

    // Stub implementations for unused callbacks
    void PhysXBackend::onConstraintBreak(PxConstraintInfo *constraints, PxU32 count) {}
    void PhysXBackend::onWake(PxActor **actors, PxU32 count) {}
    void PhysXBackend::onSleep(PxActor **actors, PxU32 count) {}

    void PhysXBackend::onAdvance(const PxRigidBody *const *bodyBuffer, const PxTransform *poseBuffer,
                                 const PxU32 count) {}

#endif
}

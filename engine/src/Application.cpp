#include <string>
#include <memory>
#include <thread>
#include <algorithm>
#include <format>
#include <optional>
#include <utility>
#include <vector>

#include <math/DeterministicMath.hpp>
#include <math/FloatEnvironment.hpp>
#include <math/MathRegistrar.hpp>
#include <profiler/Profiler.hpp>
#include <renderer/common/IMaterial.hpp>
#include <renderer/common/IMesh.hpp>
#include <renderer/common/RenderTypes.hpp>
#include <renderer/common/Renderer.hpp>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#include "engine/Application.hpp"
#include "engine/Version.hpp"
#include "engine/diagnostics/ProcessMemory.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/rendering/MeshPass.hpp"
#include "engine/rendering/PostProcessStack.hpp"
#include "engine/rendering/RenderTexture.hpp"
#include "engine/Time.hpp"
#include "engine/rendering/RenderSettings.hpp"
#include "engine/audio/AudioSystem.hpp"
#include "engine/Logger.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/ProjectSettings.hpp"
#include "engine/io/ProjectFile.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/network/NetworkClient.hpp"
#include "engine/network/NetworkValidation.hpp"
#include "engine/particles/ParticleBackendSelection.hpp"
#include "engine/physics/GpuStatus.hpp"
#include "engine/physics2d/Physics2DWorld.hpp"
#include "engine/physics/PhysicsBackendKind.hpp"
#include "engine/physics/jolt/JoltBackend.hpp"
#include "engine/physics/physx/PhysXBackend.hpp"
#include "engine/plugins/PluginEvents.hpp"
#include "engine/softbody/SoftBodyBackendSelection.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"
#endif
#include "engine/ui/UISystem.hpp"

using namespace N2Engine;

// The Particles and SoftBodies rows of a build without that module (N2ENGINE_USE_PARTICLES, N2ENGINE_USE_SOFTBODIES, set on
// this file by engine/CMakeLists.txt): the rest of the row is unchanged, and this is added to its detail
#ifndef N2ENGINE_PARTICLES_ENABLED
static constexpr std::string_view kParticlesLeftOut = "; not in this build (N2ENGINE_USE_PARTICLES is OFF): ParticleSystems do nothing";
#endif
#ifndef N2ENGINE_SOFTBODIES_ENABLED
static constexpr std::string_view kSoftBodiesLeftOut = "; not in this build (N2ENGINE_USE_SOFTBODIES is OFF): SoftBodies do nothing";
#endif

Application::Application()
{
    _profileRecorder.SetGpuTimer(
        [this]
        {
            std::string whyNot = "nothing is drawn: there is no renderer";
            if (Renderer::Common::IRenderer *const renderer = _window.GetRenderer();
                renderer != nullptr && renderer->StartGpuTimings(whyNot))
            {
                Profiling::GpuTimed();
            }
            else
            {
                Profiling::GpuNotTimed(whyNot);
            }
        },
        [this]
        {
            if (Renderer::Common::IRenderer *const renderer = _window.GetRenderer())
            {
                renderer->StopGpuTimings();
            }
        });
    // UI first: an element under the pointer takes it, and the world pick doesn't run
    _pointerDispatcher.SetUIHitProvider(UI::UISystem::MakeApplicationHitProvider());
}

Application& Application::GetInstance()
{
    static Application instance;
    return instance;
}

Window& Application::GetWindow()
{
    return _window;
}

Camera* Application::GetMainCamera() const
{
    return _mainCamera.get();
}

///
///@details Inits with default data:
/// <b>projectPath</b>: "" (unset)
/// <b>physicsBackend</b>: PhysX
/// <b>renderBackend</b>: OpenGL
namespace
{
    std::string_view RenderBackendName(Config::ApplicationOptions::RenderBackend backend)
    {
        switch (backend)
        {
        case Config::ApplicationOptions::RenderBackend::OPENGL:
            return "OpenGL";
        case Config::ApplicationOptions::RenderBackend::VULKAN:
            return "Vulkan";
        case Config::ApplicationOptions::RenderBackend::SOFTWARE:
            return "Software";
        case Config::ApplicationOptions::RenderBackend::WEBGPU:
            return "WebGPU";
        case Config::ApplicationOptions::RenderBackend::NONE:
            return "None";
        }
        return "Unknown";
    }
}

EngineHealth Application::Init()
{
    return Init({
        .projectPath = "",
        .physicsBackend = Config::ApplicationOptions::PhysicsBackend::PHYSX,
        .renderBackend = Config::ApplicationOptions::RenderBackend::OPENGL,
        .isHeadless = false,
    });
}

EngineHealth Application::Init(const Config::ApplicationOptions &options)
{
    // A second Init re-created the camera and physics backend under live scenes and opened another window
    if (_initialized)
    {
        Logger::Warn("Application::Init called again; ignored (call Shutdown first to re-initialize)");
        return _health;
    }
    _initialized = true;
    Plugins::PluginEvents::Open();

#ifdef N2ENGINE_DEBUG
    Logger::InitializeDebugConsoleHelper();
#endif
    _health = {};
    _quitRequested = false;
    SubsystemStatus windowStatus{.name = "Window"};
    SubsystemStatus rendererStatus{.name = "Renderer"};
    SubsystemStatus physicsStatus{.name = "Physics"};
    SubsystemStatus audioStatus{.name = "Audio"};
    SubsystemStatus scriptingStatus{.name = "Scripting"};

    // The project file is read once here: determinism.luaSeed must be set before the Lua state is created, math.simdTier
    // before anything else runs (and so before any scene loads), and physics.gpu is read from the same file below.
    // No project, or no setting: auto, as before.
    std::optional<IO::ProjectFile> project;
    if (!options.projectPath.empty())
    {
        if (auto loaded = IO::ProjectFile::Load(options.projectPath))
        {
            project = std::move(*loaded);
        }
    }

    // The network model, from the same project file. A bad value is reported by ApplyProjectSettings, like the others
    // here. The Deterministic preset is checked now, before anything is started: a project whose requirements are
    // unmet is refused (never silently degraded) with no window, no physics and no scene, so a host that checks
    // GetWindow().IsValid() stops. The physics backend's declarations are read from the type, because no backend
    // exists yet; none preset: nothing is checked.
    Network::NetworkSettings networkSettings;
    Network::NetworkEnvironment networkEnv;
    if (project)
    {
        networkSettings = ReadNetworkSettings(project->settings);
        // ApplicationOptions::physicsGpu false (a dedicated server): the GPU is off whatever the project says, and a
        // network preset's requirements are checked against that
        networkEnv.gpuMode = options.physicsGpu ? ReadPhysicsGpuMode(project->settings) : Physics::GpuMode::Off;
        networkEnv.simdTier = ReadMathSimdTier(project->settings);
        networkEnv.luaSeedSet = ReadDeterminismLuaSeed(project->settings).has_value();
        networkEnv.fixedTimestepSeconds = Time::GetFixedTimestep();
        if (const auto physics = project->settings.find("physics"); physics != project->settings.end() &&
                                                                    physics->is_object())
        {
            if (const auto step = physics->find("fixedTimestep");
                step != physics->end() && step->is_number() && step->get<double>() > 0.0)
            {
                networkEnv.fixedTimestepSeconds = step->get<double>();
            }
        }
    }
    networkEnv.strictFp = Math::IsStrictFp();
    // The engine-owned Sin/Cos/Atan2/... exist in every build; what is checked is that this build runs them without
    // floating-point contraction (they are compiled that way, and the answer is measured, not assumed)
    networkEnv.engineOwnedTrig = Math::IsContractionFree();
    // A network preset runs the fixed-step loop as the tick loop (SimulationClock's network modes, applied below once
    // the start goes ahead); none keeps the offline loop
    const SimulationMode presetMode = Network::SimulationModeFor(networkSettings.preset);
    networkEnv.ownedTickLoop = presetMode != SimulationMode::None;
    // physics.backend: the project's setting, else the host's option (ApplicationOptions::PhysicsBackend; AUTO is no
    // request). Chosen here, before anything is started, because the Deterministic preset is checked against the
    // SELECTED backend's declarations. Physics::ChooseBackend: nobody asked -> PhysX if it is in the build, else Jolt,
    // else none; a requested backend that is not in the build refuses a Deterministic project, and for any other
    // preset falls back (with a warning) to the other backend when that one is in the build, else runs without physics.
    std::optional<Physics::PhysicsBackendKind> requestedBackend;
    Physics::BackendRequestSource requestSource = Physics::BackendRequestSource::Auto;
    if (options.physicsBackend == Config::ApplicationOptions::PhysicsBackend::JOLT)
    {
        requestedBackend = Physics::PhysicsBackendKind::Jolt;
        requestSource = Physics::BackendRequestSource::HostOption;
    }
    else if (options.physicsBackend == Config::ApplicationOptions::PhysicsBackend::PHYSX)
    {
        requestedBackend = Physics::PhysicsBackendKind::PhysX;
        requestSource = Physics::BackendRequestSource::HostOption;
    }
    if (project)
    {
        if (const auto setting = ReadPhysicsBackend(project->settings))
        {
            requestedBackend = *setting;
            requestSource = Physics::BackendRequestSource::ProjectSetting;
        }
    }
    const Physics::BackendChoice backendChoice =
        Physics::ChooseBackend(requestedBackend, requestSource,
                               networkSettings.preset == Network::NetworkPreset::Deterministic,
                               Physics::CompiledInBackends());
    const std::optional<Physics::PhysicsBackendKind> backendKind = backendChoice.selected;
    const Physics::BackendAvailability compiledIn = Physics::CompiledInBackends();
    if (backendChoice.refused && !compiledIn.physx && !compiledIn.jolt &&
        networkSettings.preset != Network::NetworkPreset::Deterministic)
    {
        // A build with no backend at all (a PhysX-off, Jolt-off build) is what it was built as, not a failure to start
        // one: a warning, since the project or host did ask for a backend. A refused Deterministic project, and every
        // other refusal, stays an error.
        Logger::Warn(backendChoice.message);
    }
    else if (backendChoice.refused)
    {
        Logger::Error(backendChoice.message);
    }
    else if (backendChoice.fellBack)
    {
        Logger::Warn(backendChoice.message);
    }
    else if (!backendChoice.message.empty())
    {
        Logger::Info(backendChoice.message);
    }
    networkEnv.backendName = backendKind ? std::string(Physics::ToString(*backendKind)) : std::string{};
    if (backendChoice.refused && backendChoice.requested)
    {
        networkEnv.backendUnavailable = true;
        networkEnv.backendRequested = std::string(Physics::ToString(*backendChoice.requested));
        networkEnv.backendRequestSource = backendChoice.source;
    }
#ifdef N2ENGINE_PHYSX_ENABLED
    else if (backendKind == Physics::PhysicsBackendKind::PhysX)
    {
        networkEnv.hasBackend = true;
        networkEnv.backendLevel = Physics::PhysXBackend::DeclaredDeterminism(
            project && ReadPhysicsDeterministic(project->settings));
        networkEnv.backendSupportsSnapshot = Physics::PhysXBackend::kSupportsSnapshot;
        networkEnv.backendSupportsSetState = Physics::PhysXBackend::kSupportsSetState;
        networkEnv.backendFeatures = Physics::PhysXBackend::kImplementedFeatures;
    }
#endif
#ifdef N2ENGINE_JOLT_ENABLED
    else if (backendKind == Physics::PhysicsBackendKind::Jolt)
    {
        networkEnv.hasBackend = true;
        networkEnv.backendLevel = Physics::JoltBackend::DeclaredDeterminism(
            project && ReadPhysicsDeterministic(project->settings));
        networkEnv.backendSupportsSnapshot = Physics::JoltBackend::kSupportsSnapshot;
        networkEnv.backendSupportsSetState = Physics::JoltBackend::kSupportsSetState;
        networkEnv.backendFeatures = Physics::JoltBackend::kImplementedFeatures;
    }
#endif
    Network::NetworkValidation networkValidation = Network::ValidateNetwork(networkSettings, networkEnv);
    if (networkValidation.Refused())
    {
        const auto unmet = networkValidation.Unmet();
        Logger::Error(std::format("network.preset is deterministic but {} requirement{} unmet: the engine refuses to "
                                  "start this project (it never silently degrades)",
                                  unmet.size(), unmet.size() == 1 ? " is" : "s are"));
        for (const Network::NetworkRequirement *requirement : unmet)
        {
            Logger::Error(std::format("  unmet: {} - {} ({})", requirement->id, requirement->text,
                                      requirement->detail));
        }
        // The usual rows, none started, then the Network row that says why
        const std::string refusedDetail = "Not started: the network preset was refused (see Network)";
        for (const char *name : {"Window", "Renderer", "Physics", "Particles", "SoftBodies", "Audio", "Scripting"})
        {
            _health.subsystems.push_back({.name = name, .state = SubsystemState::NotStarted, .detail = refusedDetail});
        }
        // GetHealth recomposes these two rows from their base details
        _particlesBaseDetail = refusedDetail;
        _softBodiesBaseDetail = refusedDetail;
        // ...and adds the left-out note to them, so the rows returned now say the same
        for (SubsystemStatus &row : _health.subsystems)
        {
#ifndef N2ENGINE_PARTICLES_ENABLED
            if (row.name == "Particles")
            {
                row.detail += kParticlesLeftOut;
            }
#endif
#ifndef N2ENGINE_SOFTBODIES_ENABLED
            if (row.name == "SoftBodies")
            {
                row.detail += kSoftBodiesLeftOut;
            }
#endif
            if (row.name == "Audio" && !Audio::AudioSystem::IsInBuild())
            {
                row.detail += "; not in this build (N2ENGINE_USE_AUDIO is OFF)";
            }
#ifndef N2ENGINE_SCRIPTING_ENABLED
            if (row.name == "Scripting")
            {
                row.detail += "; not in this build (N2ENGINE_USE_SCRIPTING is OFF)";
            }
#endif
        }
        _health.subsystems.push_back(Network::MakeNetworkStatus(networkSettings, networkValidation));
        _initialized = false;
        return _health;
    }

#ifdef N2ENGINE_SCRIPTING_ENABLED
    // Before the first Instance(): the Lua state reads its seeds as it is created. Unset (also with no project) is
    // upstream Lua's behaviour. A bad value is reported by ApplyProjectSettings, as for physics.gpu.
    std::optional<std::uint64_t> luaSeed;
    if (project)
    {
        luaSeed = ReadDeterminismLuaSeed(project->settings);
    }
    Scripting::LuaRuntime::SetLuaSeed(luaSeed);
    if (luaSeed)
    {
        Logger::Warn("determinism.luaSeed is set: Lua's string hash seed is a constant, so keys an attacker controls "
                     "can be chosen to collide (hash flooding). Leave it unset unless the scripts' data is trusted.");
    }

    if (Scripting::LuaRuntime::Instance().Initialize())
    {
        scriptingStatus.state = SubsystemState::Running;
    }
    else
    {
        scriptingStatus.state = SubsystemState::Failed;
        scriptingStatus.detail = "Lua bindings failed to register (see log)";
    }
#else
    // A build without the scripting module (docs/project-modules.html): there is no Lua state, so nothing is started; a
    // scene's LuaComponents keep their data and run nothing
    scriptingStatus.state = SubsystemState::Disabled;
    scriptingStatus.detail = "Not in this build (N2ENGINE_USE_SCRIPTING is OFF): scripts do not run";
#endif

    // A bad value is reported by ApplyProjectSettings (the hosts call it after Init), as for physics.gpu, so it is
    // warned once, not twice
    Math::SIMDTierRequest simdRequest = Math::SIMDTierRequest::Auto;
    if (project)
    {
        simdRequest = ReadMathSimdTier(project->settings);
    }
    const Math::SIMDLevel simdLevel = Math::InitializeSIMD(simdRequest);
    if (const auto wanted = Math::ToSIMDLevel(simdRequest); wanted && *wanted != simdLevel)
    {
        Logger::Warn(std::format("math.simdTier {} is not supported on this CPU/architecture; using {} instead",
                                 Math::SIMDLevelName(*wanted), Math::SIMDLevelName(simdLevel)));
    }
    Logger::Info(std::format("Math SIMD tier: {} ({})", Math::SIMDLevelName(simdLevel),
                             simdRequest == Math::SIMDTierRequest::Auto ? "auto-detected" : "forced by math.simdTier"));
    // Likewise reported by ApplyProjectSettings
    if (const auto workers = project ? ReadJobWorkers(project->settings) : std::nullopt)
    {
        if (Jobs::WorkerPool::SetSharedWorkers(*workers))
        {
            Logger::Info(std::format("Job workers: {} (jobs.workers)", *workers));
        }
        else
        {
            Logger::Warn("jobs.workers is not used: the worker pool was in use before Application::Init");
        }
    }
    Time::Init();
    // network.preset drives the simulation mode: authoritative and deterministic switch the fixed-step loop to the
    // tick loop (whole ticks owed, never dropped; fixed dt independent of timeScale). None does not touch it, so a
    // project without a network preset starts exactly as before.
    if (presetMode != SimulationMode::None)
    {
        SetSimulationMode(presetMode);
        Logger::Info(std::format("network.preset {}: simulation mode {}", Network::ToString(networkSettings.preset),
                                 ToString(presetMode)));
    }
    // A project's rendering settings belong to that project: a second Init in the same process starts from the defaults
    Rendering::RenderSettings::SetColorSpace(Rendering::ColorSpace::Gamma);
    Rendering::RenderSettings::SetForceShaderEncode(false);

    const bool windowStarted = _window.InitWindow(options);
    // The one that started: a fallback's when options.renderBackend failed (ApplicationOptions::renderFallbacks)
    const auto activeBackend = windowStarted ? _window.GetRenderBackend() : options.renderBackend;
    std::string rendererName{RenderBackendName(activeBackend)};
    if (activeBackend != options.renderBackend)
    {
        rendererName += std::format(" ({} didn't start)", RenderBackendName(options.renderBackend));
    }
    if (windowStarted && options.renderBackend == Config::ApplicationOptions::RenderBackend::NONE)
    {
        // Deliberately no window and no renderer (a dedicated server): nothing failed, nothing is drawn
        windowStatus.state = SubsystemState::Disabled;
        windowStatus.detail = "No window: this host draws nothing";
        rendererStatus.state = SubsystemState::Disabled;
        rendererStatus.detail = "No renderer: this host draws nothing";
    }
    else if (_window.IsWindowless())
    {
        // Deliberately no window (Window::UsesNoWindow): healthy, and frames are read back instead
        windowStatus.state = SubsystemState::Disabled;
        windowStatus.detail = activeBackend == Config::ApplicationOptions::RenderBackend::WEBGPU
                                  ? "No window: the headless WebGPU renderer draws offscreen"
                              : activeBackend == Config::ApplicationOptions::RenderBackend::VULKAN
                                  ? "No window: the headless Vulkan renderer draws offscreen"
                                  : "No window: the headless software renderer draws offscreen";
        rendererStatus.state = SubsystemState::Running;
        rendererStatus.detail = rendererName + " (headless)";
    }
    else if (_window.IsValid())
    {
        windowStatus.state = SubsystemState::Running;
        rendererStatus.state = SubsystemState::Running;
        rendererStatus.detail = rendererName;
    }
    else if (_window.RendererFailed())
    {
        windowStatus.state = SubsystemState::Failed;
        windowStatus.detail = "Closed because the renderer failed";
        rendererStatus.state = SubsystemState::Failed;
        rendererStatus.detail = rendererName + ": " + _window.GetInitError();
    }
    else
    {
        windowStatus.state = SubsystemState::Failed;
        windowStatus.detail = _window.GetInitError();
        rendererStatus.detail = "Not started because the window failed";
    }

    // Created even without a window so game code can rely on GetMainCamera()
    _mainCamera = std::make_unique<Camera>();

    const Vector2i windowDimensions = _window.GetWindowDimensions();
    const float aspect = windowDimensions[0] > 0 && windowDimensions[1] > 0
                             ? static_cast<float>(windowDimensions[0]) / static_cast<float>(windowDimensions[1])
                             : 16.0f / 9.0f;

    _mainCamera->SetPerspective(45.0f, aspect, 0.1f, 100.0f);
    // _mainCamera->SetOrthographic(-10.0f, 10.0f, -10.0f, 10.0f, 0.0f, 100.0f);
    _mainCamera->SetPosition(Math::Vector3{0.0f, 0.0f, 10.0f});

    Logger::Info("Camera initialized");

    // physics.gpu comes from the project file here, not from ApplyProjectSettings (which runs after Init): the
    // physics scene is built below and its GPU flag cannot change afterwards. No project, or no setting: off, and
    // then no CUDA call is made at all. A bad value is reported by ApplyProjectSettings.
    Physics::GpuMode gpuMode = Physics::GpuMode::Off;
    bool deterministicPhysics = false; // physics.deterministic, read here for the same reason
    if (project)
    {
        gpuMode = options.physicsGpu ? ReadPhysicsGpuMode(project->settings) : Physics::GpuMode::Off;
        deterministicPhysics = ReadPhysicsDeterministic(project->settings);
    }
    // The same switch lets Auto particles and soft bodies use the renderer's compute (the WebGPU backends): read from the
    // project, whatever the physics backend is (Jolt and the web build's PhysX have no GPU of their own)
    _gpuSimulationAllowed = gpuMode != Physics::GpuMode::Off && !deterministicPhysics;

    // A fallback says so on the Physics row: "Jolt (CPU) (physics.backend is physx but this build has no PhysX
    // backend: fell back to Jolt)"
    [[maybe_unused]] const auto runningDetail = [&backendChoice](const std::string &plain)
    {
        if (!backendChoice.fellBack || !backendChoice.requested || !backendChoice.selected)
        {
            return plain;
        }
        return std::format("{} ({} but this build has no {} backend: fell back to {})", plain,
                           Physics::DescribeBackendRequest(Physics::ToString(*backendChoice.requested),
                                                           backendChoice.source),
                           Physics::DisplayName(*backendChoice.requested),
                           Physics::DisplayName(*backendChoice.selected));
    };
    if (!backendKind)
    {
        // Nothing selected: the build has no backend that could serve this project (ChooseBackend's message, already
        // logged). A refused Deterministic project never gets here.
        physicsStatus.state = SubsystemState::Disabled;
        physicsStatus.detail = backendChoice.requested
                                   ? std::format("No physics: {} but this build has no physics backend",
                                                 Physics::DescribeBackendRequest(
                                                     Physics::ToString(*backendChoice.requested), backendChoice.source))
                                   : std::string("Built without a physics backend");
    }
#ifdef N2ENGINE_JOLT_ENABLED
    else if (*backendKind == Physics::PhysicsBackendKind::Jolt)
    {
        _3DphysicsBackend = std::make_unique<Physics::JoltBackend>();
        // Before Initialize: it picks the job system (single-threaded when deterministic). physics.gpu does not apply: Jolt
        // runs on the CPU only.
        _3DphysicsBackend->SetDeterministic(deterministicPhysics);
        if (!_3DphysicsBackend->Initialize())
        {
            Logger::Error("Failed to initialize Jolt backend!");
            Logger::Warn("Physics will be disabled. Game will continue without physics simulation.");
            _3DphysicsBackend.reset();
            physicsStatus.state = SubsystemState::Failed;
            physicsStatus.detail = "Jolt failed to initialize (see log)";
        }
        else
        {
            Logger::Info("3D Physics backend initialized successfully");
            physicsStatus.state = SubsystemState::Running;
            physicsStatus.detail = runningDetail("Jolt (CPU)");
        }
    }
#endif
#ifdef N2ENGINE_PHYSX_ENABLED
    else if (*backendKind == Physics::PhysicsBackendKind::PhysX)
    {
        _3DphysicsBackend = std::make_unique<Physics::PhysXBackend>();
        // Before Initialize: the scene's GPU flag is fixed when it is created
        _3DphysicsBackend->SetGpuMode(gpuMode);
        _3DphysicsBackend->SetDeterministic(deterministicPhysics);
        if (!_3DphysicsBackend->Initialize())
        {
            Logger::Error("Failed to initialize PhysX backend!");
            Logger::Warn("Physics will be disabled. Game will continue without physics simulation.");
            _3DphysicsBackend.reset();
            physicsStatus.state = SubsystemState::Failed;
            physicsStatus.detail = "PhysX failed to initialize (see log)";
        }
        else
        {
            Logger::Info("3D Physics backend initialized successfully");
            physicsStatus.state = SubsystemState::Running;
            physicsStatus.detail = runningDetail("PhysX");
        }
    }
#endif
    else
    {
        // Unreachable: ChooseBackend selects only a backend that is in the build (CompiledInBackends)
        Logger::Error(std::format("physics.backend {} is not in this build", Physics::ToString(*backendKind)));
        physicsStatus.state = SubsystemState::Disabled;
        physicsStatus.detail = "Selected physics backend is not in this build";
    }

#ifdef N2ENGINE_PLATFORM_WEB
    // The web player runs "headless" (no window: the page shows the frames), but its sound is meant to be heard, so it
    // opens the browser's output (Emscripten's OpenAL on WebAudio) like a game with a window. The editor host, the only
    // user of the loopback stream, is not built for the web. With N2ENGINE_WEB_AUDIO=stub no device opens either, so
    // both web configurations end in the one "Subsystem Audio failed" warning. docs/web-build.html
    constexpr bool audioToLoopback = false;
#else
    const bool audioToLoopback = options.isHeadless;
#endif
    if (!options.audio)
    {
        // A dedicated server: no device of any kind is opened, so nothing can fail and nothing is streamed. The Audio
        // subsystem is never initialised; every AudioSystem call the tick makes is then a no-op, as after a failed open.
        audioStatus.state = SubsystemState::Disabled;
        audioStatus.detail = "Audio is off (ApplicationOptions::audio)";
    }
    else if (!Audio::AudioSystem::IsInBuild())
    {
        // A build without the audio module (docs/project-modules.html): nothing is opened, as for a dedicated server
        audioStatus.state = SubsystemState::Disabled;
        audioStatus.detail = "Not in this build (N2ENGINE_USE_AUDIO is OFF): there is no sound";
    }
    else if (audioToLoopback)
    {
        // Headless audio is mixed into a loopback device (nothing plays locally) and streamed to the editor
        // client; see AudioSystem::AdvanceStream and the editor protocol's GetAudio
        auto &audio = Audio::AudioSystem::Instance();
        if (audio.Initialize(Audio::AudioOutput::Loopback))
        {
            const Audio::LoopbackFormat &format = audio.GetLoopbackFormat();
            audioStatus.state = SubsystemState::Running;
            audioStatus.detail = std::format("Loopback {} Hz, {} channels, {} (streamed to the editor client)",
                                             format.sampleRate, format.channels,
                                             Audio::ToString(format.sampleFormat));
        }
        else
        {
            Logger::Warn("Headless audio is disabled: no OpenAL loopback device. The engine continues without sound.");
            audioStatus.state = SubsystemState::Failed;
            audioStatus.detail = "No OpenAL loopback device (ALC_SOFT_loopback; see log)";
        }
    }
    else if (Audio::AudioSystem::Instance().Initialize())
    {
        audioStatus.state = SubsystemState::Running;
    }
    else
    {
#ifdef N2ENGINE_PLATFORM_WEB
        // One warning, the "Subsystem Audio failed" line below: no WebAudio (a browser without it, a blocked or failed
        // AudioContext, node), exactly like a machine with no sound card
        audioStatus.state = SubsystemState::Failed;
        audioStatus.detail = "No WebAudio output: audio is off, the game continues without sound";
#else
        Logger::Error("Failed to initialize audio!");
        Logger::Warn("Audio will be disabled. Game will continue without sound.");
        audioStatus.state = SubsystemState::Failed;
        audioStatus.detail = "Could not open an audio device (see log)";
#endif
    }

    // The Network row. The Authoritative preset only warns, and does so against the backend that exists now (a
    // Deterministic project never gets here: it was refused above)
    if (networkSettings.preset == Network::NetworkPreset::Authoritative)
    {
        networkEnv.hasBackend = _3DphysicsBackend != nullptr;
        networkEnv.backendLevel = _3DphysicsBackend ? _3DphysicsBackend->GetDeterminism()
                                                    : Physics::DeterminismLevel::None;
        networkEnv.backendSupportsSnapshot = _3DphysicsBackend && _3DphysicsBackend->SupportsSnapshot();
        networkEnv.backendSupportsSetState = _3DphysicsBackend && _3DphysicsBackend->SupportsSetState();
        networkValidation = Network::ValidateNetwork(networkSettings, networkEnv);
        for (const std::string &warning : networkValidation.warnings)
        {
            Logger::Warn("network.preset is authoritative: " + warning);
        }
    }
    SubsystemStatus networkStatus = Network::MakeNetworkStatus(networkSettings, networkValidation);
    if (networkSettings.preset != Network::NetworkPreset::None)
    {
        // The backend that actually runs (not the one asked for), so the row cannot claim one that failed to start
        networkStatus.detail += std::format("; physics backend {}",
                                            _3DphysicsBackend ? std::string(_3DphysicsBackend->BackendId())
                                                              : std::string("none"));
    }
#if !N2ENGINE_NETWORK_ENABLED
    if (networkSettings.preset != Network::NetworkPreset::None)
    {
        // The sessions are not compiled in: the preset's simulation mode runs, but nothing connects
        networkStatus.detail += "; the network module is not in this build (N2ENGINE_USE_NETWORK is OFF): no session can start";
        Logger::Warn("network.preset is set, but the network module is not in this build (N2ENGINE_USE_NETWORK is OFF): "
                     "no server or client session will start");
    }
#endif
    if (presetMode != SimulationMode::None)
    {
        // The mode the application actually runs in, read back rather than assumed
        networkStatus.detail += std::format("; simulation mode {}", ToString(GetSimulationMode()));
    }

    // The Particles and SoftBodies rows follow the physics GPU probe: Disabled with the reason unless the GPU scene
    // is up (and, for each, its own feature has not failed)
    const Physics::GpuStatus noBackendGpu{gpuMode == Physics::GpuMode::Off ? Physics::GpuState::Disabled
                                                                           : Physics::GpuState::Unavailable,
                                          gpuMode == Physics::GpuMode::Off
                                              ? "physics.gpu is off"
                                              : "GPU physics unavailable: there is no physics backend (see Physics)"};
    SubsystemStatus particlesStatus = Physics::MakeParticlesStatus(
        _3DphysicsBackend ? _3DphysicsBackend->GetParticlesGpuStatus() : noBackendGpu);
    SubsystemStatus softBodiesStatus = Physics::MakeSoftBodiesStatus(
        _3DphysicsBackend ? _3DphysicsBackend->GetSoftBodiesGpuStatus() : noBackendGpu);
    _particlesBaseDetail = particlesStatus.detail;
    _softBodiesBaseDetail = softBodiesStatus.detail;
    // A module left out of this build says so on its row (GetHealth adds the same to the rows it recomposes)
#ifndef N2ENGINE_PARTICLES_ENABLED
    particlesStatus.detail += kParticlesLeftOut;
#endif
#ifndef N2ENGINE_SOFTBODIES_ENABLED
    softBodiesStatus.detail += kSoftBodiesLeftOut;
#endif

    _health.subsystems = {windowStatus,    rendererStatus, physicsStatus, particlesStatus,
                          softBodiesStatus, audioStatus,   scriptingStatus, networkStatus};
    for (const SubsystemStatus &status : _health.subsystems)
    {
        if (status.state == SubsystemState::Failed)
        {
            Logger::Warn(std::format("Subsystem {} failed: {}", status.name, status.detail));
        }
    }
    return _health;
}

/// @param initialScene The initial scene to load in SceneManager
/// @brief For testing only. An application should be configured and then the initial scene should be added later.
void Application::Init(std::unique_ptr<Scene> &&initialScene)
{
    Init();
    SceneManager::AddScene(std::move(initialScene), true);
    SceneManager::ProcessAnyPendingSceneChange();
    Logger::Info("Initial scene loaded: " + SceneManager::GetCurSceneRef().sceneName);
}

void Application::Run()
{
    if (!BeginRun())
    {
        return;
    }
    do
    {
        WaitForFrame();
    } while (RunFrame());
    EndRun();
}

bool Application::BeginRun()
{
    if (!_window.IsValid())
    {
        Logger::Error("Cannot run: no window or renderer (see GetHealth())");
        Shutdown();
        return false;
    }

    _window.Show();
    _simulationClock.ResetAccumulator();
    return true;
}

void Application::WaitForFrame()
{
    if (_framePacer.GetMaxRate() == 0 || _window.IsWindowless())
    {
        return;
    }
    const auto now = FramePacer::Clock::now();
    if (const auto left = _framePacer.Remaining(now); left > FramePacer::Clock::duration::zero())
    {
        N2_PROFILE_SCOPE(Frame, "Wait for the frame rate limit");
        FramePacer::SleepUntil(now + left);
    }
    _framePacer.FrameBegins(FramePacer::Clock::now());
}

bool Application::IsFrameDue()
{
    const auto now = FramePacer::Clock::now();
    if (!_framePacer.IsDue(now))
    {
        return false;
    }
    _framePacer.FrameBegins(now);
    return true;
}

void Application::UpdateFocus()
{
    const Platform::IPlatformHost *const host = _window.GetPlatformHost();
    const bool focused = host == nullptr || host->IsFocused();
    if (focused == _focused)
    {
        return;
    }
    _focused = focused;
    if (SceneManager::GetCurSceneIndex() != -1)
    {
        SceneManager::GetCurSceneRef().OnApplicationFocus(focused);
    }
}

Platform::SafeAreaInsets Application::GetSafeAreaInsets() const
{
    const Platform::IPlatformHost *const host = _window.GetPlatformHost();
    return host != nullptr ? host->Insets() : Platform::SafeAreaInsets{};
}

void Application::UpdateSafeArea()
{
    const Platform::SafeAreaInsets insets = GetSafeAreaInsets();
    if (insets == _safeArea)
    {
        return;
    }
    _safeArea = insets;
    if (SceneManager::GetCurSceneIndex() != -1)
    {
        SceneManager::GetCurSceneRef().OnSafeAreaChanged(insets.left, insets.top, insets.right, insets.bottom);
    }
}

bool Application::RunFrame(const TickOptions &options)
{
    if (_window.ShouldClose() || _quitRequested)
    {
        return false;
    }
    Tick(options);
    return true;
}

void Application::EndRun()
{
    // Window close and Quit() both end the run; components get OnApplicationQuit either way
    if (SceneManager::GetCurScene() != nullptr)
    {
        SceneManager::GetCurSceneRef().OnApplicationQuit();
    }
    Shutdown();
}

void Application::Tick(const TickOptions &options)
{
    // One frame record (EN5; nothing while the timers are off). The clock is only read, so the frame is the same either way
    _profileRecorder.BeginFrame(_frameStats.GetNextFrameNumber());
    if (Profiling::IsRecording() && _recordedSession != Profiling::Session())
    {
        // The first frame of a recording: RecordCounters counts from here
        _recordedSession = Profiling::Session();
        _recordedTicks = 0;
        _recordedFrames = 0;
        _recordedLuaBytes = Profiling::LuaBytes();
    }
    _frameStats.BeginFrame();
    if (options.pollEvents)
    {
        N2_PROFILE_SCOPE(Frame, "Window events");
        _window.PollEvents();
        // The platform's pixels per inch for ConstantPhysicalSize canvases (issue #478), asked every frame so a window
        // moved to another monitor follows it. A game's own UI.SetScreenDpi still wins (UISystem::GetScreenDpi)
        const Platform::IPlatformHost *host = _window.GetPlatformHost();
        UI::UISystem::SetPlatformScreenDpi(host != nullptr ? host->ScreenDpi() : 0.0f);
        UpdateFocus();
        UpdateSafeArea();
    }

    if (options.deltaSeconds)
    {
        Time::Advance(*options.deltaSeconds);
    }
    else
    {
        Time::Update();
    }
    // The frame delta itself, not a difference of float absolute times (which lost precision: ~1 ms
    // steps after 3 hours of running, 8 ms after 18). In None mode the clock keeps at most 0.25 s of it: the longest
    // frame the fixed-step loop catches up on; after a long stall (debugger, loading) it would otherwise queue hundreds
    // of physics steps and fall further behind while running them. Network modes keep all of it.
    // The fixed dt follows the clock mode every frame, so GetSimulationClock().SetMode() cannot leave the mode and
    // Time::GetFixedDeltaTime() disagreeing
    Time::SetFixedIgnoresTimeScale(_simulationClock.IsNetworked());
    // Client time dilation (netcode B6 follow-up, opt-in): an authoritative client that joined and has it enabled runs its
    // fixed ticks a little fast or slow to keep its input stamps at the suggested tick, and may be told to hold or run
    // whole ticks once (a resync). Anything else (dilation off, no client, a fixed-tick driver, another mode) leaves the
    // frame delta as it is. The fixed dt itself (Time::GetFixedDeltaTime) is never scaled.
    double frameDelta = static_cast<double>(Time::GetUnscaledDeltaTime());
    double resyncSeconds = 0.0;
#if N2ENGINE_NETWORK_ENABLED
    // Without the network module there is no client session to ask
    if (!_fixedTickDriver && _simulationClock.GetMode() == SimulationMode::Authoritative)
    {
        if (Network::NetworkClient *const client = Network::NetworkClient::Active();
            client != nullptr && client->GetTimeDilation().enabled)
        {
            frameDelta *= client->FixedStepScale();
            resyncSeconds = static_cast<double>(client->TakeFixedStepAdjustTicks()) *
                            static_cast<double>(Time::GetFixedUnscaledDeltaTime());
        }
    }
#endif
    _simulationClock.BeginFrame(frameDelta);
    if (resyncSeconds != 0.0)
    {
        _simulationClock.AddOwedSeconds(resyncSeconds);
    }
    if (SceneManager::GetCurSceneIndex() != -1)
    {
        Scene &curScene = SceneManager::GetCurSceneRef();
        // What the native plugins said since the last frame, whatever the game's clock does. A scene that is new waits for
        // its components' OnAttach, which is where scripts subscribe (a network mode runs it in a tick)
        if (curScene.HasProcessedAttachQueue())
        {
            const Diagnostics::ScopedFrameSection eventSection(_frameStats, Diagnostics::FrameSection::Update);
            N2_PROFILE_SCOPE(Plugin, "Plugin events");
            Plugins::PluginEvents::Deliver();
        }
        // Before the rest, so that everything started in a frame begins to count in the next one, and what is moved is where it belongs
        // for the fixed ticks and for OnUpdate
        {
            const Diagnostics::ScopedFrameSection tweenSection(_frameStats, Diagnostics::FrameSection::Update);
            N2_PROFILE_SCOPE(Animation, "Tweens");
            curScene.AdvanceTweens();
        }
        // None: once per frame, before the fixed steps. A network mode processes it at each tick boundary instead.
        if (!_simulationClock.IsNetworked())
        {
            curScene.ProcessAttachQueue();
        }

        {
            const Diagnostics::ScopedFrameSection fixedSection(_frameStats, Diagnostics::FrameSection::Fixed);
            if (_fixedTickDriver)
            {
                // A network session decides the ticks (it runs each through StepTicks); nothing builds up behind it. A
                // copy: the driver may remove itself
                const FixedTickDriver driver = _fixedTickDriver;
                driver(static_cast<double>(Time::GetUnscaledDeltaTime()));
                _simulationClock.ResetAccumulator();
            }
            else
            {
                while (_simulationClock.TickDue(Time::GetFixedUnscaledDeltaTime()))
                {
                    RunFixedTick(curScene);
                    _simulationClock.CompleteTick(Time::GetFixedUnscaledDeltaTime());
                }
                _simulationClock.EndFrame(Time::GetFixedUnscaledDeltaTime());
            }
        }
        {
            const Diagnostics::ScopedFrameSection updateSection(_frameStats, Diagnostics::FrameSection::Update);
            // OnMouse*: after the fixed steps (so it picks against this frame's physics) and before Update,
            // where Unity sends them
            {
                N2_PROFILE_SCOPE(UI, "Pointer and navigation events");
                _pointerDispatcher.Update();
                // UI selection by keyboard and gamepad (issue #445), after the pointer so a click can move it
                _uiNavigator.Update();
            }
            curScene.Update();
            {
                N2_PROFILE_SCOPE(Script, "Coroutines");
                curScene.AdvanceCoroutines();
            }
            curScene.LateUpdate();
            curScene.RunEntitySystems(ECS::SystemStage::Frame, Time::GetDeltaTime());
        }
    }
    else
    {
        // Nothing to step. It used to keep accumulating, so the first scene to load ran a burst of
        // catch-up fixed steps.
        _simulationClock.ResetAccumulator();
    }
    // After LateUpdate, where listeners and sources push their positions. A loopback device (headless) only
    // mixes when asked, so it is paced here by real elapsed time (no-op with a sound card), then Update
    // recycles whatever that finished.
    {
        const Diagnostics::ScopedFrameSection audioSection(_frameStats, Diagnostics::FrameSection::Audio);
        Audio::AudioSystem::Instance().AdvanceStream(Time::GetUnscaledDeltaTime());
        Audio::AudioSystem::Instance().Update();
    }
    if (options.render)
    {
        const Diagnostics::ScopedFrameSection renderSection(_frameStats, Diagnostics::FrameSection::Render);
        _window.Show();
        Render();
    }
    if (SceneManager::GetCurSceneIndex() != -1)
    {
        Scene &curScene = SceneManager::GetCurSceneRef();
        N2_PROFILE_SCOPE(Frame, "Destroyed objects");
        curScene.ProcessDestroyed();
    }
    SceneManager::ProcessAnyPendingSceneChange();
    _frameStats.EndFrame();
    if (Profiling::IsRecording())
    {
        RecordCounters();
    }
    _profileRecorder.EndFrame();
}

bool Application::RunFixedTick(Scene &scene)
{
    if (_simulationClock.IsNetworked())
    {
        // The floating-point control state is the policy's (round to nearest, denormals kept, no traps) for the whole
        // tick and what it was before is put back after it: a library called between ticks (audio, a driver) may have
        // changed it, and a tick that rounds differently is a different simulation. None mode has no guard.
        const Math::FloatEnvironmentGuard floatEnvironment;
        if (!floatEnvironment.Verified())
        {
            static bool warned = false;
            if (!warned)
            {
                warned = true;
                Logger::Error("The floating-point environment could not be set to the deterministic policy (round to "
                              "nearest, no flush-to-zero): this target ignores the write, so ticks may not match "
                              "other peers");
            }
        }
        // The tick starts: the counter moves on, then what was created during the last tick (or since) joins the
        // simulation, so it always does so at the same tick whatever the frame timing was
        _simulationClock.BeginTick();
        scene.ProcessAttachQueue();
        PhysicsUpdate(scene);
        _frameStats.NoteFixedTick();
        ++_recordedTicks;
        return true;
    }
    // Paused (timeScale 0): no fixed steps, as in Unity; stepping PhysX by 0 is an error
    if (Time::GetFixedDeltaTime() > 0.0f)
    {
        _simulationClock.BeginTick();
        PhysicsUpdate(scene);
        _frameStats.NoteFixedTick();
        ++_recordedTicks;
        return true;
    }
    return false;
}

std::uint32_t Application::StepTicks(const std::uint32_t count)
{
    if (SceneManager::GetCurSceneIndex() == -1)
    {
        return 0;
    }
    Time::SetFixedIgnoresTimeScale(_simulationClock.IsNetworked());
    Scene &curScene = SceneManager::GetCurSceneRef();
    if (!_simulationClock.IsNetworked())
    {
        curScene.ProcessAttachQueue();
    }
    std::uint32_t ran = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (SceneManager::GetCurSceneIndex() == -1 || &SceneManager::GetCurSceneRef() != &curScene)
        {
            break;
        }
        if (RunFixedTick(curScene))
        {
            ++ran;
        }
    }
    return ran;
}

void Application::SetFixedTickDriver(FixedTickDriver driver)
{
    _fixedTickDriver = std::move(driver);
}

void Application::ResetFrameClock()
{
    Time::ResetFrameClock();
    // The frame timers' interval too: the stretch since the last frame (a pause) is not a frame
    _frameStats.ResetInterval();
}

void Application::RenderGameFrame()
{
    if (!_window.IsValid())
    {
        return;
    }
    Render();
}

void Application::Shutdown()
{
    // Reverse of Init. Runs while function-local statics created during Init (e.g. the debug
    // console's log stream) are still alive; at process exit they're destroyed before this
    // singleton, so tearing subsystems down from ~Application would use them after destruction.
    // Scenes go first, while the audio sources and physics bodies their components hold can still be
    // released (left to SceneManager's static, they'd be freed after those subsystems were gone).
    _fixedTickDriver = nullptr;
    // A plugin's thread may still post: it is refused from here on, and no subscriber outlives the game
    Plugins::PluginEvents::Close();
    SceneManager::UnloadScenes();
    Audio::AudioSystem::Instance().Shutdown();
    _3DphysicsBackend.reset(); // ~PhysXBackend releases the PhysX SDK, ~JoltBackend Jolt's bodies
    _window.Shutdown();
    // A network preset's simulation mode ends with the project that selected it: the next Init (a project with no
    // network preset does not touch the mode) must start in the offline loop
    SetSimulationMode(SimulationMode::None);
    // A screen tint is the game's, like the mode: the next project starts in colour
    ClearScreenTint();
    SetMaxFrameRate(0);
    _focused = true;
    _safeArea = {};
    Rendering::MeshPass::SetBatching(Rendering::MeshBatching::Runs);
    ReleaseScreenTintBackdrop();
    _pendingCaptures.clear();
    _postProcessWarned = false;
    // The host is gone with the window: the next project's starts unknown until its host reports one
    UI::UISystem::SetPlatformScreenDpi(0.0f);
    _initialized = false;
}

void Application::RequestCapture(std::shared_ptr<Rendering::RenderTexture> texture)
{
    if (texture && std::ranges::find(_pendingCaptures, texture) == _pendingCaptures.end())
    {
        _pendingCaptures.push_back(std::move(texture));
    }
}

void Application::ApplyScenePostEffects(Scene &scene, Renderer::Common::IRenderer *renderer, const Camera &camera)
{
    // The scene's full-screen effects: the first active PostProcessStack (none, or every effect off: no pass at all)
    if (const auto *stack = scene.FindObjectByType<Rendering::PostProcessStack>(false))
    {
        const Renderer::Common::PostProcessSettings settings =
            Renderer::Common::PostProcessSettings::Sanitized(stack->GetFrameSettings());
        if (settings.IsActive())
        {
            if (renderer->SupportsPostProcess())
            {
                renderer->BeginGpuPass(Renderer::Common::GpuPass::PostProcess);
                renderer->ApplyPostProcess(settings);
            }
            else if (!_postProcessWarned)
            {
                _postProcessWarned = true;
                Logger::Warn(std::string(renderer->GetRendererName()) +
                             " has no post-processing: the PostProcessStack is ignored");
            }
        }
    }
    // Render textures: the camera's every frame, the requested ones once
    if (const auto &target = camera.GetTargetTexture())
    {
        renderer->BeginGpuPass(Renderer::Common::GpuPass::Capture);
        target->Capture(*renderer);
    }
    for (const auto &texture : std::exchange(_pendingCaptures, {}))
    {
        renderer->BeginGpuPass(Renderer::Common::GpuPass::Capture);
        texture->Capture(*renderer);
    }
}

void Application::SetScreenTint(const Renderer::Common::ScreenTint &tint)
{
    _screenTint = Renderer::Common::ScreenTint::Sanitized(tint);
}

void Application::ReleaseScreenTintBackdrop()
{
    // A destroyed renderer freed them itself, and its address may now be another renderer's
    if (_tintBackdropRenderer && !_tintBackdropLifetime.expired())
    {
        if (_tintBackdropMesh)
        {
            _tintBackdropRenderer->DestroyMesh(_tintBackdropMesh);
        }
        if (_tintBackdropMaterial)
        {
            _tintBackdropRenderer->DestroyMaterial(_tintBackdropMaterial);
        }
    }
    _tintBackdropMesh = nullptr;
    _tintBackdropMaterial = nullptr;
    _tintBackdropRenderer = nullptr;
    _tintBackdropLifetime.reset();
}

bool Application::DrawScreenTintBackdrop(Renderer::Common::IRenderer *renderer)
{
    if (_tintBackdropRenderer && (_tintBackdropRenderer != renderer || _tintBackdropLifetime.expired()))
    {
        ReleaseScreenTintBackdrop(); // another renderer, or a new one at the old one's address
    }
    if (!_tintBackdropRenderer)
    {
        _tintBackdropRenderer = renderer;
        _tintBackdropLifetime = renderer->GetLifetimeToken();
    }
    if (!_tintBackdropMesh)
    {
        // The whole clip space, at depth 0 (inside both OpenGL's -1..1 and Vulkan/WebGPU's 0..1), drawn with identity
        // matrices; culling is off, so its winding does not matter
        Renderer::Common::MeshData quad;
        quad.vertices = {
            {{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
        };
        quad.indices = {0, 1, 2, 0, 2, 3};
        _tintBackdropMesh = renderer->CreateMesh(quad);
    }
    if (!_tintBackdropMaterial)
    {
        // The renderer owns its standard shader. Unlit output is written as authored in both colour spaces, as the
        // clear colour is
        if (Renderer::Common::IShader *shader = renderer->GetStandardUnlitShader())
        {
            _tintBackdropMaterial = renderer->CreateMaterial(shader, nullptr);
        }
    }
    if (!_tintBackdropMesh || !_tintBackdropMaterial)
    {
        return false;
    }

    const Common::Color &clearColor = _window.clearColor;
    _tintBackdropMaterial->SetInt("uHasTexture", 0);
    _tintBackdropMaterial->SetColor("uAlbedo", clearColor.r, clearColor.g, clearColor.b, clearColor.a);

    static constexpr float Identity[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                           0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    renderer->SetViewProjection(Identity, Identity);
    // Neither depth-tested nor written, not blended: it replaces the clear colour where it covers and leaves the depth
    // buffer cleared. The software renderer keeps such a draw where it was submitted (only depth-writing runs are sorted),
    // so it stays under the scene there too
    Renderer::Common::RenderState state;
    state.depthTest = false;
    state.depthWrite = false;
    state.cull = Renderer::Common::CullMode::None;
    state.blend = false;
    renderer->DrawMesh(_tintBackdropMesh, Identity, _tintBackdropMaterial, state);
    return true;
}

void Application::Render()
{
    // The main camera exists after Init; before it (a host driving a bare window) a default one stands in
    static const Camera fallbackCamera;
    Render(_mainCamera ? *_mainCamera : fallbackCamera);
}

void Application::Render(const Camera &camera, const bool screenSpaceUI, const Vector2i &overlayInWorld)
{
    auto *renderer = _window.GetRenderer();
    if (!renderer)
    {
        return;
    }

    // The screen tint is a frame-scoped modifier of the renderer, like the stage dim: set for the scene pass only and
    // never left on, whatever throws
    struct ResetScreenTint
    {
        Renderer::Common::IRenderer *renderer;
        ~ResetScreenTint() { renderer->SetScreenTint(Renderer::Common::ScreenTint{}); }
    } resetScreenTint{renderer};

    // The clear colour is no draw, so no shader tints it: when the tint covers the whole frame it is tinted here, as
    // the scene's draws are; a partial circle gets a tinted backdrop quad of it in the scene pass (DrawScreenTintBackdrop)
    const Vector2i frameSize = _window.GetRenderDimensions();
    const bool tintCoversFrame =
        _screenTint.CoversWholeTarget(static_cast<float>(frameSize[0]), static_cast<float>(frameSize[1]));
    if (tintCoversFrame)
    {
        const Common::Color &clearColor = _window.clearColor;
        float r = clearColor.r, g = clearColor.g, b = clearColor.b;
        Renderer::Common::ScreenTint::Saturated(r, g, b, _screenTint.saturation);
        renderer->Clear(r, g, b, clearColor.a);
    }
    else
    {
        _window.Clear();
    }
    renderer->BeginFrame();

    if (SceneManager::GetCurSceneIndex() != -1)
    {
        auto &curScene = SceneManager::GetCurSceneRef();

        renderer->SetScreenTint(_screenTint);
        if (_screenTint.IsActive() && !tintCoversFrame)
        {
            // First, before every scene draw (it sets its own matrices; the camera's are set next)
            DrawScreenTintBackdrop(renderer);
        }

        const Matrix4 &viewMatrix = camera.GetViewMatrix();
        const Matrix4 &projectionMatrix = camera.GetProjectionMatrix();
        renderer->SetViewProjection(viewMatrix.Data(), projectionMatrix.Data());
        {
            N2_PROFILE_SCOPE(Render, "Lights");
            const Renderer::Common::SceneLightingData sceneLightingData = curScene.CollectLighting();
            renderer->UpdateSceneLighting(sceneLightingData, camera.GetPosition());
        }

        curScene.Render(renderer, camera);
        // The screen tint is the scene's: the UI is drawn over it in its own colours (in Unity, overlay UI is drawn after
        // the full-screen passes)
        renderer->SetScreenTint(Renderer::Common::ScreenTint{});
        // Post-processing and render-texture captures (issue #445): over the scene, under the UI
        {
            N2_PROFILE_SCOPE(Render, "Post-processing");
            ApplyScenePostEffects(curScene, renderer, camera);
        }
        N2_PROFILE_SCOPE(UI, "UI pass");
        renderer->BeginGpuPass(Renderer::Common::GpuPass::UI);
        // The UI pass, over the scene: canvases in sort order, in window coordinates (the cursor's space), or
        // over the frame's own size when Window::SetRenderSize set one (the editor's viewport)
        if (overlayInWorld[0] > 0 && overlayInWorld[1] > 0)
        {
            // The editor view's UI: in the world, under the camera's view again (the post effects may have set their own)
            renderer->SetViewProjection(viewMatrix.Data(), projectionMatrix.Data());
            UI::UISystem::RenderOverlayInWorld(curScene, renderer, overlayInWorld);
        }
        else if (screenSpaceUI)
        {
            UI::UISystem::Render(curScene, renderer, _window.GetRenderDimensions());
        }
    }

    {
        N2_PROFILE_SCOPE(Render, "Submit the frame");
        renderer->EndFrame();
    }
    N2_PROFILE_SCOPE(Render, "Present");
    renderer->Present();
}

void Application::Quit()
{
    // A request, honoured at the end of the current frame: this used to std::exit(0) from wherever it
    // was called (usually inside a component or Lua callback, with scenes and the Lua stack live).
    // Run() then calls OnApplicationQuit and shuts down; hosts without Run() check IsQuitRequested().
    Logger::Info("Quit requested");
    GetInstance()._quitRequested = true;
}

void Application::SetScriptQuitAllowed(const bool allowed)
{
    _scriptQuitAllowed = allowed;
    _scriptQuitWarned = false;
}

bool Application::IsScriptQuitAllowed()
{
    return _scriptQuitAllowed;
}

void Application::QuitFromScript()
{
    if (_scriptQuitAllowed)
    {
        Quit();
        return;
    }
    if (!_scriptQuitWarned)
    {
        _scriptQuitWarned = true;
        Logger::Warn("Application.Quit is ignored on an editor host");
    }
}

void Application::OnWindowResize(const int width, const int height) const
{
    if (_mainCamera && width > 0 && height > 0)
    {
        // Calculate new aspect ratio
        const float newAspect = static_cast<float>(width) / static_cast<float>(height);

        // Update camera's aspect ratio - this will automatically trigger
        // projection matrix recalculation on next frame
        _mainCamera->UpdateAspectRatio(newAspect);

        // Logger::Info("Window resized to " + std::to_string(width) + "x" + std::to_string(height) + ", aspect ratio: " + std::to_string(newAspect));
    }
}

Diagnostics::ProfileEnvironment Application::DescribeForProfile() const
{
    Diagnostics::ProfileEnvironment environment;
    environment.engineVersion = std::string(EngineVersion());
#ifdef N2ENGINE_DEBUG
    environment.build = "Debug";
#else
    environment.build = "Release";
#endif
#if defined(__EMSCRIPTEN__)
    environment.platform = "web";
#elif defined(__ANDROID__)
    environment.platform = "android";
#elif defined(_WIN32)
    environment.platform = "windows";
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    environment.platform = "ios";
#elif defined(__APPLE__)
    environment.platform = "macos";
#else
    environment.platform = "linux";
#endif
#if defined(__EMSCRIPTEN__)
    environment.architecture = "wasm32";
#elif defined(__x86_64__) || defined(_M_X64)
    environment.architecture = "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    environment.architecture = "arm64";
#else
    environment.architecture = "other";
#endif
    if (SceneManager::GetCurSceneIndex() != -1)
    {
        environment.scene = SceneManager::GetCurSceneRef().sceneName;
    }
    if (const Renderer::Common::IRenderer *const renderer = _window.GetRenderer())
    {
        environment.renderer = renderer->GetRendererName();
        environment.device = renderer->GetGpuName();
        const Vector2i size = _window.GetRenderDimensions();
        environment.width = size[0];
        environment.height = size[1];
    }
    environment.headless = _window.IsWindowless();
    environment.maxFrameRate = GetMaxFrameRate();
    environment.fixedTimestep = Time::GetFixedTimestep();
    environment.workers = Jobs::WorkerPool::Shared().WorkerCount();
    environment.logicalCores = std::thread::hardware_concurrency();
    return environment;
}
void Application::RecordCounters()
{
    using Profiling::Category;
    static constinit Profiling::ScopeName drawCalls{Category::Render, "Draw calls"};
    static constinit Profiling::ScopeName triangles{Category::Render, "Triangles"};
    static constinit Profiling::ScopeName components{Category::Component, "Components"};
    static constinit Profiling::ScopeName fixedTicks{Category::Frame, "Fixed ticks"};
    static constinit Profiling::ScopeName bodies{Category::Physics, "Active bodies"};
    static constinit Profiling::ScopeName processMemory{Category::Frame, "Process memory (bytes)"};
    if (const Renderer::Common::IRenderer *const renderer = _window.GetRenderer();
        renderer != nullptr && renderer->SupportsRenderCounters())
    {
        const Renderer::Common::RenderCounters &counters = renderer->GetLastFrameCounters();
        Profiling::Counter(drawCalls, static_cast<double>(counters.drawCalls));
        Profiling::Counter(triangles, static_cast<double>(counters.triangles));
    }
    if (SceneManager::GetCurSceneIndex() != -1)
    {
        Profiling::Counter(components, static_cast<double>(SceneManager::GetCurSceneRef().GetComponentCount()));
    }
    Profiling::Counter(fixedTicks, static_cast<double>(std::exchange(_recordedTicks, 0)));
    if (_3DphysicsBackend)
    {
        if (const auto stats = _3DphysicsBackend->GetStats())
        {
            Profiling::Counter(bodies, static_cast<double>(stats->activeBodies));
        }
    }
#ifdef N2ENGINE_SCRIPTING_ENABLED
    static constinit Profiling::ScopeName luaMemory{Category::Lua, "Lua memory (bytes)"};
    static constinit Profiling::ScopeName luaAllocated{Category::Lua, "Lua allocated (bytes)"};
    Profiling::Counter(luaMemory, static_cast<double>(Scripting::LuaRuntime::Instance().GetMemoryUsed()));
    const std::uint64_t bytes = Profiling::LuaBytes();
    Profiling::Counter(luaAllocated, static_cast<double>(bytes - std::exchange(_recordedLuaBytes, bytes)));
#endif
    // A system call: now and then is enough for something that changes slowly
    if (_recordedFrames++ % 32 == 0)
    {
        if (const auto memory = Diagnostics::QueryProcessMemory())
        {
            Profiling::Counter(processMemory, static_cast<double>(memory->workingSetBytes));
        }
    }
}
void Application::PhysicsUpdate(const Scene &scene)
{
    // After the 3D step. Looked up each time: FixedUpdate may have created the world, and without a 2D component there is none,
    // so a 3D game pays a null check. A shared reference, so an event handler that clears the scene cannot free it mid-dispatch.
    const auto step2D = [&scene]
    {
        if (const std::shared_ptr<Physics2D::Physics2DWorld> world = scene._physics2DWorld)
        {
            N2_PROFILE_SCOPE(Physics, "2D step");
            world->Step(Time::GetFixedDeltaTime());
        }
    };
    if (auto *world = scene.GetPhysics2DWorld())
    {
        world->ApplyPendingChanges();
    }

    if (_3DphysicsBackend)
    {
        {
            N2_PROFILE_SCOPE(Physics, "Apply physics changes");
            _3DphysicsBackend->ApplyPendingChanges();
        }
        scene.FixedUpdate();
        scene.RunEntitySystems(ECS::SystemStage::Fixed, Time::GetFixedDeltaTime());
        // The frame record's physicsMs: the backend's step, the sync and the callbacks (FixedUpdate is the game's)
        const Diagnostics::ScopedFrameSection physicsSection(_frameStats, Diagnostics::FrameSection::Physics);
        {
            N2_PROFILE_SCOPE(Physics, "Simulate");
            _3DphysicsBackend->Update(Time::GetFixedDeltaTime());
        }
        // Sync physics results back to GameObjects
        {
            N2_PROFILE_SCOPE(Physics, "Sync transforms");
            _3DphysicsBackend->SyncTransforms();
        }
        // notify collision events
        {
            N2_PROFILE_SCOPE(Physics, "Collision callbacks");
            _3DphysicsBackend->ProcessCollisionCallbacks();
        }
        step2D();
    }
    else
    {
        scene.FixedUpdate();
        scene.RunEntitySystems(ECS::SystemStage::Fixed, Time::GetFixedDeltaTime());
        // Only with a 2D world: a project with no physics at all reports no physics time
        if (scene._physics2DWorld)
        {
            const Diagnostics::ScopedFrameSection physicsSection(_frameStats, Diagnostics::FrameSection::Physics);
            step2D();
        }
    }
}

const EngineHealth& Application::GetHealth() const
{
    // Each row's state is the physics backend's status for that feature as it is now (Disabled, Running, Failed):
    // a GPU that stopped working for particles after Init (the PhysX backend gave up on its GPU particle backend)
    // shows on the Particles row and only there; the SoftBodies row has its own failure state.
    // The Particles detail names the backends the live ParticleSystems use; without any it is the status's own detail.
    if (auto it = std::ranges::find(_health.subsystems, std::string_view("Particles"), &SubsystemStatus::name);
        it != _health.subsystems.end())
    {
        std::string baseDetail = _particlesBaseDetail;
        if (_3DphysicsBackend)
        {
            const SubsystemStatus current = Physics::MakeParticlesStatus(_3DphysicsBackend->GetParticlesGpuStatus());
            it->state = current.state;
            baseDetail = current.detail;
        }
        it->detail = Particles::ParticleUsage::Compose(baseDetail);
#ifndef N2ENGINE_PARTICLES_ENABLED
        it->detail += kParticlesLeftOut;
#endif
    }
    // The SoftBodies detail names the backends the live SoftBody components use (without any it is the status's own
    // detail, so the row is what Init made), also with no physics backend (every body then runs on the CPU).
    if (auto it = std::ranges::find(_health.subsystems, std::string_view("SoftBodies"), &SubsystemStatus::name);
        it != _health.subsystems.end())
    {
        std::string baseDetail = _softBodiesBaseDetail;
        if (_3DphysicsBackend)
        {
            const SubsystemStatus current = Physics::MakeSoftBodiesStatus(_3DphysicsBackend->GetSoftBodiesGpuStatus());
            it->state = current.state;
            baseDetail = current.detail;
        }
        it->detail = SoftBodies::SoftBodyUsage::Compose(baseDetail);
#ifndef N2ENGINE_SOFTBODIES_ENABLED
        it->detail += kSoftBodiesLeftOut;
#endif
    }
    return _health;
}

Renderer::Common::IGpuCompute* Application::GetGpuCompute(std::weak_ptr<const void>* lifetime)
{
    Renderer::Common::IRenderer* renderer = _window.GetRenderer();
    if (!renderer)
    {
        return nullptr;
    }
    Renderer::Common::IGpuCompute* compute = renderer->GetCompute();
    if (!compute || !compute->IsUsable())
    {
        return nullptr;
    }
    if (lifetime)
    {
        *lifetime = renderer->GetLifetimeToken();
    }
    return compute;
}

Physics::IPhysicsBackend* Application::Get3DPhysicsBackend() const
{
    return _3DphysicsBackend.get();
}

void Application::SetSimulationMode(const SimulationMode mode)
{
    [[maybe_unused]] const bool modeChanged = _simulationClock.GetMode() != mode;
    _simulationClock.SetMode(mode);
#ifdef N2ENGINE_SCRIPTING_ENABLED
    if (modeChanged)
    {
        // A new simulation session gets the Time warnings again
        Scripting::Bindings::ResetSimTimeWarnings();
    }
#endif
    // Global Time state follows the Application's mode, not any SimulationClock instance's
    Time::SetFixedIgnoresTimeScale(_simulationClock.IsNetworked());
}

void Application::Set3DPhysicsBackend(std::unique_ptr<Physics::IPhysicsBackend> backend)
{
    _3DphysicsBackend = std::move(backend);
}

void Application::RenderEditorFrame()
{
    if (!_window.IsValid())
    {
        return;
    }
    _window.PollEvents();
    Time::Update();
    Audio::AudioSystem::Instance().Update();
    Render();
}

void Application::RenderEditorFrame(const Camera &camera, const EditorStageView &view)
{
    if (!_window.IsValid())
    {
        return;
    }
    Time::Update();
    Audio::AudioSystem::Instance().Update();

    auto *renderer = _window.GetRenderer();
    if (!renderer)
    {
        return;
    }
    // The dim is a frame-scoped modifier of the renderer: never left on, whatever throws
    struct ResetStageDim
    {
        Renderer::Common::IRenderer *renderer;
        ~ResetStageDim() { renderer->SetStageDim(0.0f); }
    } resetStageDim{renderer};

    _window.Clear();
    renderer->BeginFrame();

    Scene *stage = SceneManager::GetCurScene();
    renderer->SetViewProjection(camera.GetViewMatrix().Data(), camera.GetProjectionMatrix().Data());
    Renderer::Common::SceneLightingData lighting;
    if (view.backdrop != nullptr)
    {
        // In Scene: the prefab is lit as it would be in the scene
        lighting = view.backdrop->CollectLighting();
    }
    else if (stage != nullptr)
    {
        lighting = stage->CollectLighting();
        if (view.defaultLight && lighting.directionalLights.empty() && lighting.pointLights.empty() &&
            lighting.spotLights.empty())
        {
            Renderer::Common::DirectionalLightData light;
            light.direction = Math::Vector3(EditorStageView::DefaultLightDirectionX, EditorStageView::DefaultLightDirectionY,
                                            EditorStageView::DefaultLightDirectionZ).Normalized();
            light.intensity = EditorStageView::DefaultLightIntensity;
            lighting.directionalLights.push_back(light);
        }
    }
    renderer->UpdateSceneLighting(lighting, camera.GetPosition());

    if (view.backdrop != nullptr)
    {
        renderer->SetStageDim(view.backdropDim);
        view.backdrop->Render(renderer, camera, view.hiddenBackdropObject);
        renderer->SetStageDim(0.0f);
    }
    if (stage != nullptr)
    {
        stage->Render(renderer, camera);
        if (view.overlayInWorld[0] > 0 && view.overlayInWorld[1] > 0)
        {
            UI::UISystem::RenderOverlayInWorld(*stage, renderer, view.overlayInWorld);
        }
    }

    renderer->EndFrame();
    renderer->Present();
}

void Application::RenderEditorFrame(const Camera &camera, const Vector2i &overlayInWorld)
{
    if (!_window.IsValid())
    {
        return;
    }
    // A scene view is not the game: no window events or input (the host's client drives it), and no screen-space UI over
    // the frame (in the world when the editor asks for it)
    Time::Update();
    Audio::AudioSystem::Instance().Update();
    Render(camera, false, overlayInWorld);
}
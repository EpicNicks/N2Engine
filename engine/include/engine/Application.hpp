#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <renderer/common/RenderState.hpp>

#include "engine/config/ApplicationOptions.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/FramePacer.hpp"
#include "engine/Window.hpp"
#include "engine/Camera.hpp"
#include "engine/Health.hpp"
#include "engine/SimulationClock.hpp"
#include "engine/diagnostics/FrameStats.hpp"
#include "engine/diagnostics/ProfileRecorder.hpp"
#include "engine/physics/IPhysicsBackend.hpp"
#include "engine/platform/PlatformHost.hpp"
#include "engine/input/PointerDispatcher.hpp"
#include "engine/ui/UINavigator.hpp"

namespace Renderer::Common
{
    class IRenderer;
    class IMesh;
    class IMaterial;
}

namespace N2Engine
{
    class GameObject;

    /**
     * What the editor's prefab stage draws with the loaded scene (Application::RenderEditorFrame(camera, view)): the loaded
     * scene is the stage (the prefab's tree), and the open scene is parked by the editor host.
     */
    struct EditorStageView
    {
        /// In Scene mode: the parked scene, drawn first and dimmed (RenderState::dim) behind the stage, whose lights light
        /// both draws. Null in Isolated mode (the stage alone).
        Scene *backdrop = nullptr;
        /// An object of the backdrop whose whole subtree is not drawn: the prefab instance the stage is shown in place of
        const GameObject *hiddenBackdropObject = nullptr;
        /// How much the backdrop is dimmed (0..1)
        float backdropDim = DefaultBackdropDim;
        /// Isolated mode: when the stage has no light of its own, its lighting gets one directional light (DefaultLight*)
        bool defaultLight = false;
        /// The stage's screen-space canvases drawn in the world, laid out for a screen of this size
        /// (UI::UISystem::RenderOverlayInWorld); none when either side is 0 or less
        Vector2i overlayInWorld{0, 0};

        static constexpr float DefaultBackdropDim = 0.65f;
        /// The stage's default light: from above, slightly from the front left, neutral white
        static constexpr float DefaultLightDirectionX = -0.35f;
        static constexpr float DefaultLightDirectionY = -1.0f;
        static constexpr float DefaultLightDirectionZ = -0.45f;
        static constexpr float DefaultLightIntensity = 1.0f;
    };

    /// What one Application::Tick does besides simulating
    struct TickOptions
    {
        /// Poll the window's events and update the input system (Window::PollEvents) at the start of the frame
        bool pollEvents = true;
        /// Draw the frame (and present it) at the end. A host that renders on request (the editor's play child)
        /// turns it off and calls RenderGameFrame when a client asks for a picture.
        bool render = true;
        /// Advance time by exactly this many seconds (a step) instead of reading the clock. nullopt: the clock.
        std::optional<double> deltaSeconds;
    };

    class Application
    {
        friend class SceneManager;

    private:
        Window _window;
        std::unique_ptr<Camera> _mainCamera;
        std::unique_ptr<Physics::IPhysicsBackend> _3DphysicsBackend = nullptr;
        Input::PointerDispatcher _pointerDispatcher;
        UI::UINavigator _uiNavigator;
        // mutable: GetHealth adds the live ParticleSystems to the Particles row's detail
        mutable EngineHealth _health;
        std::string _particlesBaseDetail; // the Particles row's detail as Init made it (the GPU probe's)
        std::string _softBodiesBaseDetail; // the same for the SoftBodies row
        // physics.gpu is auto or on and physics.deterministic is off (read by Init): Auto particles and soft bodies may
        // run on the renderer's GPU compute (IsGpuSimulationAllowed)
        bool _gpuSimulationAllowed = false;
        bool _quitRequested = false;
        bool _focused = true;
        /// What the components were last told (UpdateSafeArea)
        Platform::SafeAreaInsets _safeArea;
        FramePacer _framePacer;
        static inline bool _scriptQuitAllowed = true;
        static inline bool _scriptQuitWarned = false;
        bool _initialized = false; // from Init until Shutdown
        // Decides how many fixed ticks each Tick runs (its accumulator is the catch-up time carried from one Tick to the
        // next) and owns the tick counter
        SimulationClock _simulationClock;
        std::function<void(double)> _fixedTickDriver;
        // Where each Tick's time goes (EN5): off until a host asks (the editor's GetEngineStats)
        Diagnostics::FrameStats _frameStats;
        // A profiler recording (issue #644): when it begins and ends. Counts for RecordCounters.
        Diagnostics::ProfileRecorder _profileRecorder;
        std::uint32_t _recordedSession = 0;
        std::uint32_t _recordedTicks = 0;
        std::uint32_t _recordedFrames = 0;
        std::uint64_t _recordedLuaBytes = 0;
        // The screen tint of the game's scene pass (SetScreenTint): none by default
        Renderer::Common::ScreenTint _screenTint{};
        // The screen tint's backdrop (DrawScreenTintBackdrop): a full-screen quad and an unlit material, made on the
        // renderer that first needs them; the lifetime token tells whether that renderer still exists
        Renderer::Common::IRenderer *_tintBackdropRenderer = nullptr;
        std::weak_ptr<const void> _tintBackdropLifetime;
        Renderer::Common::IMesh *_tintBackdropMesh = nullptr;
        Renderer::Common::IMaterial *_tintBackdropMaterial = nullptr;
        // One-shot captures (RequestCapture) waiting for the next scene pass
        std::vector<std::shared_ptr<Rendering::RenderTexture>> _pendingCaptures;
        bool _postProcessWarned = false;

    private:
        /// After the scene pass, before the UI: the scene's PostProcessStack, then the camera's target texture and the
        /// pending captures (issue #445)
        void ApplyScenePostEffects(Scene &scene, Renderer::Common::IRenderer *renderer, const Camera &camera);
        /// Under a screen tint that covers only part of the frame, draws the clear colour again as a full-screen quad
        /// with the tint (depth not tested or written, before any scene draw), so the bare background inside the circle
        /// is tinted as the scene is. False when the renderer cannot make the quad
        bool DrawScreenTintBackdrop(Renderer::Common::IRenderer *renderer);
        /// Frees the backdrop's quad and material, on their renderer only if it still exists
        void ReleaseScreenTintBackdrop();
        /// Installs the UI hit provider (UI::UISystem) on the pointer dispatcher
        Application();
        void Render();
        /// Draws the current scene as seen by `camera`, and, when `screenSpaceUI` is set, the screen-space UI pass over it
        /// (what Render does with the main camera). World-space canvases are part of the scene and always draw. A non-empty
        /// `overlayInWorld` draws the screen-space canvases in the world instead, laid out for a screen of that size
        /// (UI::UISystem::RenderOverlayInWorld: the editor view's UI).
        void Render(const Camera &camera, bool screenSpaceUI = true, const Vector2i &overlayInWorld = Vector2i{0, 0});
        void PhysicsUpdate(const Scene &scene);
        /// The counters of the frame that ends, for the profiler recording in progress
        void RecordCounters();
        /// One fixed tick of `scene`: in None mode the physics step (FixedUpdate, the backend, the transform sync),
        /// unless the time scale is 0; in a network mode the same after the tick counter moves on and the attach queue is
        /// processed. True if a step ran.
        bool RunFixedTick(Scene &scene);

    public:
        Application(const Application &) = delete;
        Application& operator=(const Application &) = delete;
        static Application& GetInstance();

        /// @returns the state of each subsystem; the engine keeps running with whatever started
        EngineHealth Init();
        EngineHealth Init(const Config::ApplicationOptions &options);
        void Init(std::unique_ptr<Scene> &&initialScene);
        void Run();

        /**
         * Run() in three parts, for a host whose loop is not its own to block: the web player, where the browser calls a
         * frame function and a blocking while loop would freeze the tab (emscripten_set_main_loop). Run() is exactly
         * BeginRun, then RunFrame until it returns false, then EndRun, so the frame, the fixed-step accumulator and the
         * ending are the same on every platform.
         * BeginRun: false (after shutting down, with the error logged) when there is no valid window and renderer;
         * otherwise it clears the fixed-step accumulator and returns true.
         * RunFrame: false, without ticking, once the window should close or Quit() was called; otherwise one Tick.
         * EndRun: OnApplicationQuit on the current scene, then Shutdown. Call it once, after RunFrame returned false.
         */
        [[nodiscard]] bool BeginRun();
        [[nodiscard]] bool RunFrame(const TickOptions &options = TickOptions{});
        void EndRun();

        /**
         * A maximum frame rate, in frames a second (docs/application.html#max-frame-rate); 0, the default: none. Clamped to
         * FramePacer's lowest and highest. With V-sync on, the lower of the two holds. It doesn't change the fixed step, the time
         * scale or the audio: a frame that comes later simply has a longer delta. Shutdown clears it. Lua:
         * Application.SetMaxFrameRate.
         */
        void SetMaxFrameRate(const int framesPerSecond) { _framePacer.SetMaxRate(framesPerSecond); }
        [[nodiscard]] int GetMaxFrameRate() const { return _framePacer.GetMaxRate(); }
        /// Sleeps until the maximum frame rate allows the next frame: called by a loop of its own before each RunFrame (Run, the
        /// Android player). Returns at once without a maximum, or without a window: a headless run is as fast as it can be.
        void WaitForFrame();
        /// For a loop that the system drives (the web, iOS): false when this frame is to be left out, all of it, input included.
        /// True counts as the beginning of the frame.
        [[nodiscard]] bool IsFrameDue();

        /// Whether the player's input goes to the game (docs/platform.html#focus), as of the last frame or lifecycle event
        [[nodiscard]] bool IsFocused() const { return _focused; }
        /// Asks the platform, and tells the scene's components when it changed (Component::OnApplicationFocus). Tick does it after
        /// the window's events; a player whose frames stop as the focus goes calls it when it hears of that.
        void UpdateFocus();

        /// How far the system draws over each edge of the window (a notch, the home indicator, bars), in pixels; zeros where it
        /// doesn't, or without a window (docs/platform.html#safe-area). Asks the platform, which may know only after some frames.
        [[nodiscard]] Platform::SafeAreaInsets GetSafeAreaInsets() const;
        /// Tells the scene's components when the insets are other ones than they were last told (Component::OnSafeAreaChanged;
        /// at first zeros). Tick does it after the window's events.
        void UpdateSafeArea();

        /**
         * One frame of the game, exactly the body of Run()'s loop (which calls it until the window closes or Quit): window
         * events, Time::Update, the fixed steps (physics, FixedUpdate), the pointer dispatch, Update, coroutines,
         * LateUpdate, audio, the frame, then destroyed objects and a pending scene change. A host with its own loop (the
         * editor's play child, which has to answer its client between frames) calls this instead of Run().
         * Without a current scene it still advances time and draws.
         */
        void Tick(const TickOptions &options = TickOptions{});
        /**
         * How the fixed-step loop runs (see SimulationClock): None, the default, is the offline loop exactly as it has
         * always been. Authoritative and Deterministic are the tick-owned loop of the network presets: the fixed delta
         * ignores the time scale (which then only scales what Update sees), the attach queue is processed at each tick
         * boundary instead of once per frame, and no frame time is dropped (a clock behind reports it through the
         * SimulationClock's behind handler; one more than SimulationClock::MaxOwedSeconds behind with no handler
         * resyncs by dropping the owed time, with a warning). Init sets it from network.preset (none leaves it alone), Shutdown puts
         * it back to None, and a host or a test may set it directly. Does not touch the tick counter; going to None
         * keeps at most 0.25 s of carried time.
         */
        void SetSimulationMode(SimulationMode mode);
        [[nodiscard]] SimulationMode GetSimulationMode() const { return _simulationClock.GetMode(); }
        /// The clock that decides the ticks: its catch-up limit, behind handler and accumulator
        [[nodiscard]] SimulationClock& GetSimulationClock() { return _simulationClock; }
        [[nodiscard]] const SimulationClock& GetSimulationClock() const { return _simulationClock; }
        /**
         * Runs exactly `count` fixed ticks of the current scene, headless: no window events, no clock, no Update,
         * coroutines, LateUpdate, drawing or destroyed-object cleanup, and the accumulator is not touched. Each tick is
         * the one a Tick runs. In None mode the attach queue is processed once first (as a frame would) and no tick runs
         * while the time scale is 0; a network mode processes it at every tick boundary and has no such pause. Returns the
         * ticks that ran (0 without a current scene).
         */
        std::uint32_t StepTicks(std::uint32_t count);
        /// Runs the frame's fixed ticks in place of the clock (netcode C5): called with the frame's unscaled delta
        using FixedTickDriver = std::function<void(double unscaledDeltaSeconds)>;
        /**
         * Hands the fixed-step loop to a network session (RollbackRuntime). While a driver is set, each Tick calls it once
         * with the frame's unscaled delta where it would run its own fixed steps, and the driver decides which ticks run
         * and runs each with StepTicks(1) (a lockstep or rollback session runs a tick only when its inputs allow, and a
         * rollback resimulates ticks the clock already counted); the clock's accumulator is cleared after it, so no time
         * builds up behind the driver. Everything else of the frame is unchanged. An empty function gives the loop back;
         * Shutdown clears it.
         */
        void SetFixedTickDriver(FixedTickDriver driver);
        [[nodiscard]] bool HasFixedTickDriver() const { return static_cast<bool>(_fixedTickDriver); }
        /// Makes the next Tick measure its frame from now rather than from the last Tick: call it when ticking resumes
        /// after a pause, so the pause isn't one long frame
        void ResetFrameClock();
        /// Draws one frame of the current scene from the main camera (with the screen-space UI), without simulating,
        /// polling events or advancing time: what a Tick with render off leaves undone. Does nothing without a window
        /// and a renderer.
        void RenderGameFrame();
        /// Shuts subsystems down in reverse order of Init. Run() and Quit() call it; hosts that don't use
        /// Run() (e.g. the editor) should call it before returning from main, so teardown doesn't depend
        /// on static destruction order. Safe to call more than once, or without Init.
        void Shutdown();
        /// Draws one frame of the current scene from the main camera, without simulating (the editor's RenderFrame)
        void RenderEditorFrame();
        /**
         * Draws one frame of the current scene as seen by `camera`, without simulating: the editor's viewport, which
         * has a camera of its own (the editor camera) and so needs neither a Camera component in the scene nor the
         * game's main camera. It differs from RenderEditorFrame() in the camera (the view and projection, and the
         * position the lit shaders see) and in two ways that suit a scene view: it draws no screen-space UI over the frame
         * (the game's HUD overlay; world-space canvases are scene objects and still draw), and it doesn't poll window events
         * or read input. With a non-empty `overlayInWorld` (both sides above 0) the screen-space canvases are drawn in the
         * world instead, laid out for a screen of that size, after the scene and its post-processing
         * (UI::UISystem::RenderOverlayInWorld). Does nothing without a window and a renderer.
         */
        void RenderEditorFrame(const Camera &camera, const Vector2i &overlayInWorld = Vector2i{0, 0});
        /**
         * RenderEditorFrame(camera) for the editor's prefab stage: the loaded scene (the stage) as seen by `camera`, with
         * what `view` adds. In Isolated mode (no backdrop) the stage alone, lit by its own lights, or by one default
         * directional light when it has none and view.defaultLight is set. In Scene mode, in one frame sharing depth: the
         * backdrop first with the renderer's stage dim set to view.backdropDim (IRenderer::SetStageDim, so every draw of
         * it carries the dim) and view.hiddenBackdropObject's subtree left out, then the stage undimmed; the backdrop's
         * lights light both. The loaded scene is drawn even when SceneManager has no current index (the stage is never a
         * stored scene). No screen-space UI over the frame; with a non-empty view.overlayInWorld the stage's screen-space
         * canvases in the world, after the stage. Does nothing without a window and a renderer.
         */
        void RenderEditorFrame(const Camera &camera, const EditorStageView &view);

        /// Requests a quit at the end of the current frame (Run() then calls OnApplicationQuit and
        /// shuts down). Safe to call from components and Lua.
        static void Quit();
        [[nodiscard]] bool IsQuitRequested() const { return _quitRequested; }
        /// Forgets a quit request (Init does too). For tests, which share one Application for the whole process.
        void ResetQuitRequest() { _quitRequested = false; }

        /// Whether Lua's Application.Quit() does anything. It does in a game (the default) and in the editor's --play
        /// child, which is a game; the editor host that edits (N2EditorHost without --play) clears it, because a script
        /// in a scene a client loaded must not be able to end the host. A refused call logs one warning and does
        /// nothing; C++ callers of Quit() are not affected. Setting it also re-arms that warning.
        static void SetScriptQuitAllowed(bool allowed);
        [[nodiscard]] static bool IsScriptQuitAllowed();
        /// What the Lua binding of Application.Quit calls: Quit() if scripts may quit, else one warning
        static void QuitFromScript();

        /**
         * The screen tint (Renderer::Common::ScreenTint: a saturation inside or outside a circle on the screen; the
         * time-stop and full-screen grey effects, effects design stage E2). Render draws the scene with it
         * (IRenderer::SetScreenTint) and clears it on the renderer before the screen-space UI pass, so the HUD stays in
         * colour. The clear colour is tinted too: on the CPU when the tint covers the whole frame
         * (ScreenTint::CoversWholeTarget), else by a full-screen quad of the clear colour drawn with the tint before the
         * scene (DrawScreenTintBackdrop: one more draw while a partial circle is set). Taken through
         * ScreenTint::Sanitized. Stays until changed or cleared; Shutdown clears it. Lua: Screen.SetTint, Screen.ClearTint.
         * RenderEditorFrame(camera) shares Render's scene pass and so draws it too; the prefab stage's frame does not.
         */
        void SetScreenTint(const Renderer::Common::ScreenTint &tint);
        void ClearScreenTint() { _screenTint = Renderer::Common::ScreenTint{}; }
        [[nodiscard]] const Renderer::Common::ScreenTint& GetScreenTint() const { return _screenTint; }

        /**
         * Fills `texture` once with the next frame's scene (issue #445; docs/post-processing.html): at the end of the next
         * Render's scene pass, after its post-processing and before the screen-space UI (RenderTexture::Capture). A texture
         * asked for twice before that frame is captured once. Null is ignored. Lua: Camera:RenderToTexture(rt). Shutdown
         * forgets the requests.
         */
        void RequestCapture(std::shared_ptr<Rendering::RenderTexture> texture);
        /// The captures still waiting for a frame
        [[nodiscard]] std::size_t GetPendingCaptureCount() const { return _pendingCaptures.size(); }
        /// Forgets the captures still waiting
        void ClearPendingCaptures() { _pendingCaptures.clear(); }

        [[nodiscard]] Camera* GetMainCamera() const;
        Window& GetWindow();
        /// Sends OnMouse* to the object under the pointer; Run updates it each frame before Scene::Update. Its UI
        /// hit provider is UI::UISystem's, so UI elements under the pointer get the callbacks before the world.
        Input::PointerDispatcher& GetPointerDispatcher() { return _pointerDispatcher; }

        /// The UI selection moved by the keyboard and gamepads (issue #445); Run updates it each frame after the
        /// pointer, before Scene::Update
        UI::UINavigator& GetUINavigator() { return _uiNavigator; }

        void OnWindowResize(int width, int height) const;

        [[nodiscard]] Physics::IPhysicsBackend* Get3DPhysicsBackend() const;

        /**
         * The general-purpose GPU compute of the window's renderer (Renderer::Common::IRenderer::GetCompute), when it has
         * one that works: today the WebGPU renderer's, so in practice the browser's. nullptr for every other renderer and
         * without a renderer. `lifetime`, when given, gets the renderer's lifetime token: the compute must not be called
         * once it has expired. The WebGPU particle and soft-body backends run on it.
         */
        [[nodiscard]] Renderer::Common::IGpuCompute* GetGpuCompute(std::weak_ptr<const void>* lifetime = nullptr);
        /// Whether a ParticleSystem or SoftBody asking for Auto may run on GetGpuCompute: physics.gpu is auto or on and
        /// physics.deterministic is off (as Init read them; false before Init). An explicit WebGPU request ignores it.
        [[nodiscard]] bool IsGpuSimulationAllowed() const { return _gpuSimulationAllowed; }
        /// For tests and headless tools that run without Init
        void SetGpuSimulationAllowed(bool allowed) { _gpuSimulationAllowed = allowed; }
        /// Installs a physics backend without Init, for headless tools and tests (Init needs a window).
        /// Replaces and destroys any existing backend; pass nullptr to remove it.
        void Set3DPhysicsBackend(std::unique_ptr<Physics::IPhysicsBackend> backend);

        /// Subsystem states as of the end of Init. The Particles row's state is the GPU probe's with the particle
        /// feature's own failure on top (see Physics::MakeParticlesStatus); once ParticleSystems exist its detail
        /// also says which backends they use ("ParticleSystems: 2 CPU"). With none, the row is exactly what Init
        /// made. The SoftBodies row (Physics::MakeSoftBodiesStatus) is built the same way from its own failure
        /// state: a particle failure never changes it and the reverse.
        [[nodiscard]] const EngineHealth& GetHealth() const;

        /**
         * Per-frame timers of Tick (EN5): each Tick is one frame record, with the fixed-step loop, the physics step inside
         * it, Update (pointer dispatch, Update, coroutines, LateUpdate), audio and drawing timed. Off by default (one
         * branch per section); a host turns it on (the editor host at its first GetEngineStats). The timers read the
         * steady clock only, so the simulation is the same with them on or off.
         */
        [[nodiscard]] Diagnostics::FrameStats& GetFrameStats() { return _frameStats; }
        [[nodiscard]] const Diagnostics::FrameStats& GetFrameStats() const { return _frameStats; }

        /// Records what the frames do, for a capture file (docs/profiler.html). Tick tells it where a frame begins and ends.
        [[nodiscard]] Diagnostics::ProfileRecorder& GetProfileRecorder() { return _profileRecorder; }
        /// What a capture says about where it was made: the build, the renderer, the scene, the settings
        [[nodiscard]] Diagnostics::ProfileEnvironment DescribeForProfile() const;
    };
}

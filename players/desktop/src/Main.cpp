// The N2Engine desktop player (build targets stage 1; docs/build-targets.html#player): runs one game, the folder that
// holds its project.n2proj and assets/. A package made by tools/n2build puts the game in a "game" folder beside this
// executable, which is where the player looks when no folder is given. It takes what lua_project (a demo project, which
// keeps its own executable) solved: the folder argument, --renderer and its usage errors, the window title, --console-log.
//
// A game starts from the project's startupScene (a .scene file) when it names one, else from assets/scene.lua, the
// script that builds the scene (lua_project, the web player and the Triangle-Like port start that way).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "PlayerOptions.hpp"
#include "engine/Application.hpp"
#include "engine/Logger.hpp"
#include "engine/ProjectSettings.hpp"
#include "engine/Window.hpp"
#include "engine/config/PlayerConfig.hpp"
#include "engine/input/InputScript.hpp"
#include "engine/io/BuildTargets.hpp"
#include "engine/io/ProjectFile.hpp"
#include "engine/io/Vfs.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/plugins/ProjectPlugins.hpp"
#if !defined(_WIN32)
#include "engine/platform/WindowIcon.hpp"
#endif
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/ProjectScenes.hpp"
#include "engine/sceneManagement/SceneFile.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#endif
#include <renderer/common/RendererConfig.hpp>

namespace
{
    using namespace N2Engine;

    /// On stderr: the Logger has no console output until Application::Init (and none in Release)
    void Report(const std::string_view message)
    {
        std::fprintf(stderr, "%.*s\n", static_cast<int>(message.size()), message.data());
    }

    /// The folder holding this executable, as the system says it; empty when it does not
    std::filesystem::path SystemExecutableDir()
    {
#if defined(_WIN32)
        std::wstring buffer(MAX_PATH, L'\0');
        for (;;)
        {
            const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (length == 0)
            {
                break;
            }
            if (length < buffer.size())
            {
                buffer.resize(length);
                return std::filesystem::path(buffer).parent_path();
            }
            buffer.resize(buffer.size() * 2);
        }
#elif defined(__APPLE__)
        std::uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string buffer(size, '\0');
        if (size != 0 && _NSGetExecutablePath(buffer.data(), &size) == 0)
        {
            // The path the program was started by, which may be a link to it
            std::error_code error;
            const auto self = std::filesystem::canonical(buffer.c_str(), error);
            if (!error)
            {
                return self.parent_path();
            }
        }
#else
        std::error_code error;
        if (const auto self = std::filesystem::read_symlink("/proc/self/exe", error); !error)
        {
            return self.parent_path();
        }
#endif
        return {};
    }

    /// The folder holding this executable (not the working directory: a package is started from anywhere), guessed from
    /// argv0 when the system does not say
    std::filesystem::path ExecutableDir(const char *argv0)
    {
        if (std::filesystem::path folder = SystemExecutableDir(); !folder.empty())
        {
            return folder;
        }
        std::error_code error;
        const auto absolute = std::filesystem::absolute(argv0 != nullptr ? argv0 : "", error);
        return error ? std::filesystem::current_path() : absolute.parent_path();
    }

    /// The build target this player is
#if defined(_WIN32)
    constexpr const char *PlatformTarget = "windows";
#elif defined(__APPLE__)
    constexpr const char *PlatformTarget = "macos";
#else
    constexpr const char *PlatformTarget = "linux";
#endif

    /// build.targets.<this platform>.renderer, when the project names one
    std::optional<std::string> ProjectRenderer(const IO::ProjectFile &project)
    {
        const nlohmann::json targets = IO::BuildTargets::Of(project);
        if (const auto settings = targets.find(PlatformTarget); settings != targets.end() && settings->is_object())
        {
            if (const auto renderer = settings->find("renderer"); renderer != settings->end() && renderer->is_string())
            {
                return renderer->get<std::string>();
            }
        }
        return std::nullopt;
    }

#if !defined(_WIN32)
    /// The project's icon on the window (Linux) or the Dock (macOS), read from the game's own files
    /// (docs/build-targets.html#icon). A Windows player has it in its executable. One that can't be read is a warning
    void ApplyProjectIcon(Window &window, const IO::ProjectFile &project)
    {
        const std::string icon = IO::BuildTargets::IconOf(project, PlatformTarget);
        if (icon.empty())
        {
            return;
        }
        const std::filesystem::path file = IO::ResourceLoader::Instance().Resolve(IO::ResourcePath(icon));
        const auto bytes = IO::Vfs::Instance().ReadBytesCapped(file, Platform::MaxIconFileBytes);
        if (!bytes)
        {
            Logger::Warn(std::format("The icon {} could not be read: {}", icon, bytes.error()));
            return;
        }
        const auto images = Platform::MakeWindowIcons(*bytes);
        if (!images)
        {
            Logger::Warn(std::format("The icon {} is not a picture the player reads: {}", icon, images.error()));
            return;
        }
        window.SetIcon(*images);
    }
#endif

    /// The config file's window mode, vsync and maximum frame rate (none means anything without a window)
    void ApplyDisplaySettings(Application &application, const Config::PlayerConfig &config)
    {
        Window &window = application.GetWindow();
        if (config.windowMode)
        {
            window.SetWindowMode(*config.windowMode == "fullscreen" ? WindowMode::Fullscreen
                                 : *config.windowMode == "borderless" ? WindowMode::BorderlessWindowed
                                                                      : WindowMode::Windowed);
        }
        if (config.vsync)
        {
            window.SetVSync(*config.vsync);
        }
        application.SetMaxFrameRate(config.maxFrameRate.value_or(0));
    }

    /// The project's first scene: its startupScene when it names one, else what assets/scene.lua builds. The project's
    /// other scenes are registered, for SceneManager.LoadScene
    bool StartGame(const IO::ProjectFile &project)
    {
        if (!project.startupScene.empty())
        {
            for (const std::string &other : project.scenes)
            {
                if (other != project.startupScene)
                {
                    RegisterSceneFile(other);
                }
            }
            const auto file = IO::ResourceLoader::Instance().Load<SceneFile>(IO::ResourcePath(project.startupScene));
            if (file == nullptr)
            {
                Logger::Error(std::format("The startup scene {} could not be read (see the log)", project.startupScene));
                return false;
            }
            std::unique_ptr<Scene> scene = Scene::FromJSON(file->GetData(), true);
            if (scene == nullptr)
            {
                Logger::Error(std::format("The startup scene {} is not a valid scene (see the log)", project.startupScene));
                return false;
            }
            scene->SetUUID(file->GetUUID());
            SceneManager::AddScene(std::move(scene), true);
            SceneManager::ProcessAnyPendingSceneChange();
            return true;
        }

        SceneManager::AddScene(Scene::Create(project.name.empty() ? std::string("Game") : project.name), true);
        SceneManager::ProcessAnyPendingSceneChange();
#ifdef N2ENGINE_SCRIPTING_ENABLED
        return Scripting::LuaRuntime::Instance().RunFile(IO::ResourcePath("res://scene.lua"));
#else
        // No scripting module in this build (docs/project-modules.html): a game starts from its startupScene alone
        Logger::Error("The project names no startupScene, and this build has no scripting module to run assets/scene.lua");
        return false;
#endif
    }

    /// The game's loop with --profile, --fixed-fps or --input: until the recording is over or the frames are run, or the game quits
    int RunMeasured(Application &application, const Player::PlayerOptions &options, const IO::ProjectFile &project,
                    std::optional<Input::InputScript> script)
    {
        // The keys are the script's alone while it plays, also after its last operation
        struct Installed
        {
            Input::InjectedInput input;
            ~Installed()
            {
                if (Input::KeySource::Get() == &input.Keys())
                {
                    Input::KeySource::Set(nullptr);
                }
            }
        } injected;
        if (script)
        {
            Input::KeySource::Set(&injected.input.Keys());
        }
        const bool profiling = options.profile.Given();
        std::optional<bool> vsync;
        if (profiling && !options.profile.keepFrameLimits && !options.headless &&
            application.GetWindow().SetVSync(false))
        {
            vsync = false;
        }
        TickOptions tick;
        if (options.fixedFps)
        {
            tick.deltaSeconds = 1.0 / *options.fixedFps;
        }
        if (!application.BeginRun())
        {
            return 1;
        }
        const Diagnostics::ProfileRecorder &recorder = application.GetProfileRecorder();
        int frames = 0;
        const auto runFrame = [&]
        {
            if (script)
            {
                script->BeforeFrame(injected.input);
            }
            return application.RunFrame(tick);
        };
        while (runFrame())
        {
            ++frames;
            if (profiling ? recorder.GetState() == Diagnostics::ProfileState::Finished ||
                                recorder.GetState() == Diagnostics::ProfileState::Idle
                          : options.frames && frames >= *options.frames)
            {
                break;
            }
            if (!profiling || options.profile.keepFrameLimits)
            {
                application.WaitForFrame();
            }
        }
        int code = 0;
        if (profiling)
        {
            // Before the game is taken down: its renderer and its scene are described
            Diagnostics::ProfileEnvironment environment = application.DescribeForProfile();
            environment.host = "player";
            environment.game = project.name;
            environment.vsync = vsync;
            environment.fixedFrameSeconds = tick.deltaSeconds.value_or(0.0);
            if (options.inputFile)
            {
                const std::u8string name = options.inputFile->filename().u8string(); // no folders: a capture is shared
                environment.input.assign(name.begin(), name.end());
            }
            if (!options.profile.keepFrameLimits)
            {
                environment.maxFrameRate = 0;
            }
            const auto written = Diagnostics::FinishProfile(application, options.profile, environment);
            Report(written ? *written : written.error());
            code = written ? 0 : 1;
        }
        application.EndRun();
        return code;
    }
}

int main(int argc, char *argv[])
{
    using namespace N2Engine;

    const std::string programName = argc > 0 ? std::filesystem::path(argv[0]).filename().string() : "n2player";
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i)
    {
        args.emplace_back(argv[i]);
    }
    const auto parsed = Player::ParsePlayerArguments(args);
    if (!parsed)
    {
        Report(parsed.error());
        Report(Player::PlayerUsage(programName));
        return 1;
    }
    Player::PlayerOptions options = *parsed;
    if (options.help)
    {
        std::printf("%s\n", Player::PlayerUsage(programName).c_str());
        return 0;
    }
#if !N2ENGINE_RENDERER_VULKAN
    // A renderer left out of this build (docs/project-modules.html): say so before anything starts, not as a window failure
    if (options.renderBackend == Config::ApplicationOptions::RenderBackend::VULKAN)
    {
        Report("--renderer vulkan: this player was built without the Vulkan renderer (the game's build.modules.vulkan is false, "
               "or N2ENGINE_RENDERER_VULKAN is OFF). Use --renderer opengl or software.");
        return 1;
    }
#endif
    // Read before anything starts: a mistake in it is not a run that did nothing
    std::optional<Input::InputScript> script;
    if (options.inputFile)
    {
        auto loaded = Input::InputScript::Load(*options.inputFile);
        if (!loaded)
        {
            Report(std::format("--input {}: {}", options.inputFile->string(), loaded.error()));
            return 1;
        }
        if (loaded->LeftOut() > 0)
        {
            Report(std::format("--input: {} screenshot and expectLog operations are left out", loaded->LeftOut()));
        }
        script = std::move(*loaded);
    }
    const std::filesystem::path defaultGameDir = ExecutableDir(argc > 0 ? argv[0] : nullptr) / "game";
    if (options.projectDir.empty())
    {
        options.projectDir = defaultGameDir;
    }

    // A packaged game is one pack (game.n2pack, zip or 7z) mounted where its folder would be (docs/packs.html); the engine
    // then opens that folder as it opens any project, reading every file through the mount
    const auto isDirectory = [](const std::filesystem::path &p) {
        std::error_code error;
        return std::filesystem::is_directory(p, error);
    };
    const auto isFile = [](const std::filesystem::path &p) {
        std::error_code error;
        return std::filesystem::is_regular_file(p, error);
    };
    const Player::GameLocation game = Player::ResolveGame(options.projectDir, isDirectory, isFile);
    options.projectDir = game.projectDir;
    if (!game.pack.empty())
    {
        auto mount = IO::Pack::Open(game.pack);
        if (!mount)
        {
            Report(std::format("The game's pack can't be read: {}", mount.error()));
            return 1;
        }
        IO::Vfs::Instance().Mount(std::filesystem::absolute(game.projectDir), std::move(*mount));
    }

    // The project file first: the window's title is the game's name, and a folder without one is not a game
    const auto project = IO::ProjectFile::Load(options.projectDir);
    if (!project)
    {
        Report(std::format("{} is not a game folder: {}", options.projectDir.string(), project.error()));
        Report(Player::PlayerUsage(programName));
        return 1;
    }

    if (options.consoleLog)
    {
        Logger::InitializeDebugConsoleHelper();
    }

    // The player config file (--config, else the game's user data folder) and, with the project, the renderer
    std::error_code configError;
    const std::filesystem::path configFile =
        options.configFile ? std::filesystem::absolute(*options.configFile, configError)
                           : project->UserDataPath() / Config::PlayerConfig::FileName;
    if (options.configFile && !isFile(configFile))
    {
        Report(std::format("--config: {} is not a file", options.configFile->string()));
        return 1;
    }
    Config::PlayerConfig config;
    std::vector<std::string> configWarnings;
    if (auto loaded = Config::PlayerConfig::Load(configFile))
    {
        config = std::move(loaded->config);
        for (const std::string &warning : loaded->warnings)
        {
            configWarnings.push_back(std::format("Player config: {}", warning));
        }
    }
    else if (options.configFile)
    {
        // Named on the command line: running on other settings would hide the mistake
        Report(std::format("--config: {} could not be read: {}", options.configFile->string(), loaded.error()));
        return 1;
    }
    else
    {
        configWarnings.push_back(std::format("Player config could not be read ({}): it is ignored", loaded.error()));
    }

    const std::optional<std::string> projectRenderer = ProjectRenderer(*project);
    Config::RendererChoice choice;
    if (options.headless || options.rendererGiven)
    {
        // --headless is the software renderer (the options say so); --renderer is taken as it is, with no fallback
        choice.backend = options.renderBackend;
        choice.source = Config::RendererSource::CommandLine;
    }
    else
    {
        choice = Config::ChooseRenderer(config.renderer, projectRenderer, Config::VulkanRendererBuilt());
    }
    Config::SetPlayerStartup({
        .configFile = configFile,
        .projectRenderer = projectRenderer,
        .source = choice.source,
        .requested = choice.backend,
    });

    Application &application = Application::GetInstance();
    application.Init({
        // Init reads the project's own settings (physics.backend among them); AUTO: no preference of the player's
        .projectPath = options.projectDir.string(),
        .physicsBackend = Config::ApplicationOptions::PhysicsBackend::AUTO,
        .renderBackend = choice.backend,
        // --headless: no window at all, the software renderer offscreen (Window::UsesNoWindow)
        .isHeadless = options.headless,
        .renderFallbacks = choice.fallbacks,
    });
    if (!application.GetWindow().IsValid())
    {
        Logger::Error("No window or renderer; see the subsystem warnings above");
        return 1;
    }
    const std::string title = project->name.empty() ? std::string("N2Engine") : project->name;
#if defined(N2ENGINE_DEBUG)
    application.GetWindow().SetTitle(
        std::format("{} ({})", title, Player::RenderBackendTitle(application.GetWindow().GetRenderBackend())));
#else
    application.GetWindow().SetTitle(title);
#endif
    // After Init, so the lines reach the console it installs
    for (const std::string &warning : configWarnings)
    {
        Logger::Warn(warning);
    }
    for (const std::string &warning : choice.warnings)
    {
        Logger::Warn(warning);
    }
    ApplyDisplaySettings(application, config);
    // Before the game loads, so that a slow start has a window, a dark one
    application.GetWindow().Show();

    // As the editor host opens a project: its projectId is the asset UUID namespace, user:// is the project's own
    // folder, and its settings apply
    IO::ResourceUUID::Initialize(project->projectId);
    IO::ResourceLoader::Instance().Initialize(options.projectDir, project->UserDataPath());
    for (const std::string &problem : ApplyProjectSettings(project->settings))
    {
        Logger::Warn("Project settings: " + problem);
    }

#if !defined(_WIN32)
    if (!options.headless)
    {
        ApplyProjectIcon(application.GetWindow(), *project);
    }
#endif

    // The project's native plugins (build.plugins; docs/scripting-lua.html#native-plugins), before any of its scripts
    // run. A package holds their libraries beside this executable, found only where the system says that is
    const Player::PluginFolders pluginFolders =
        Player::ResolvePluginFolders(game, SystemExecutableDir(), defaultGameDir);
    Plugins::LoadGamePlugins(*project, {.packageDirectory = pluginFolders.packageDirectory,
                                        .projectDirectory = pluginFolders.projectDirectory});

    // --scene: as if the project named it
    IO::ProjectFile played = *project;
    if (!options.scene.empty())
    {
        if (!played.startupScene.empty())
        {
            played.scenes.push_back(played.startupScene); // still there for SceneManager.LoadScene
        }
        played.startupScene = options.scene;
    }
    const bool profiling = options.profile.Given();
    if (profiling)
    {
        // Before the game loads: without warm-up frames its loading is in the capture
        if (std::string error; !application.GetProfileRecorder().Begin(options.profile.request, error))
        {
            Report("--profile: " + error);
            return 1;
        }
    }
    if (!StartGame(played))
    {
        return 1;
    }

    if (profiling || options.fixedFps || script)
    {
        return RunMeasured(application, options, played, std::move(script));
    }
    if (!options.frames)
    {
        application.Run();
        return 0;
    }
    if (!application.BeginRun())
    {
        return 1;
    }
    for (int frame = 0; frame < *options.frames && application.RunFrame(); ++frame)
    {
    }
    application.EndRun();
    return 0;
}

// The Android player (build targets stage 8; docs/android.html): the library n2androidplayer, which libn2game.so and other
// host apps link. RunPlayer runs the activity's event loop; the engine starts when the first window arrives, then runs one
// frame per loop turn while the app is in the foreground (the OS owns the loop: Application::BeginRun, RunFrame, EndRun).
//
// The game is one pack. Unless the host's source hook names another, it is game.n2pack in the APK's assets, copied once to
// the app's files folder (an APK asset is not a file the pack reader can seek in). It is mounted where the game's folder
// would be, as on the desktop.
#include "AndroidPlayer.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <android/api-level.h>
#include <android/asset_manager.h>
#include <android/log.h>
#include <dlfcn.h>
#include <game-activity/GameActivity.h>
#include <game-activity/native_app_glue/android_native_app_glue.h>

#include <engine/Application.hpp>
#include <engine/Logger.hpp>
#include <engine/ProjectSettings.hpp>
#include <engine/diagnostics/ProfileOptions.hpp>
#include <engine/input/InputSystem.hpp>
#include <engine/input/Mouse.hpp>
#include <engine/input/Touchscreen.hpp>
#include <engine/io/ProjectFile.hpp>
#include <engine/io/ResourceLoader.hpp>
#include <engine/io/ResourcePath.hpp>
#include <engine/io/ResourceUUID.hpp>
#include <engine/io/Vfs.hpp>
#include <engine/plugins/ProjectPlugins.hpp>
#include <engine/sceneManagement/ProjectScenes.hpp>
#include <engine/sceneManagement/Scene.hpp>
#include <engine/sceneManagement/SceneFile.hpp>
#include <engine/sceneManagement/SceneManager.hpp>
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include <engine/scripting/LuaRuntime.hpp>
#endif

#include "AndroidHost.hpp"

#if N2ENGINE_ANDROID_VULKAN
#include <vulkan/vulkan.h>
#endif

namespace
{
    using namespace N2Engine;

#if N2ENGINE_ANDROID_VULKAN
    /// Whether the device's loader finds a Vulkan 1.1 GPU
    bool DeviceHasVulkan()
    {
        // vkEnumerateInstanceVersion is Vulkan 1.1: looked up, not linked (the NDK's libvulkan.so for API 26 is 1.0 only),
        // and a loader without it is a 1.0 one
        const auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
            vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
        uint32_t version = VK_API_VERSION_1_0;
        if (enumerateVersion == nullptr || enumerateVersion(&version) != VK_SUCCESS || version < VK_API_VERSION_1_1)
        {
            return false;
        }
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo = &app;
        VkInstance instance = VK_NULL_HANDLE;
        if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS)
        {
            return false;
        }
        uint32_t devices = 0;
        const bool found = vkEnumeratePhysicalDevices(instance, &devices, nullptr) == VK_SUCCESS && devices > 0;
        vkDestroyInstance(instance, nullptr);
        return found;
    }
#endif

    /**
     * Whether to draw with Vulkan (build targets stage 12): only in a build with the Vulkan renderer
     * (N2ENGINE_ANDROID_VULKAN), when the host says the project asks for it (without a wantsVulkan hook it always does)
     * and the device has Vulkan. Everything else keeps the software renderer, so one APK runs everywhere. The project is
     * asked first, so a software project makes no Vulkan instance.
     */
    bool ChooseVulkan([[maybe_unused]] const IO::ProjectFile &project, [[maybe_unused]] const Android::PlayerHooks &hooks)
    {
#if N2ENGINE_ANDROID_VULKAN
        if (hooks.wantsVulkan && !hooks.wantsVulkan(project))
        {
            Logger::Info("N2Engine Android player: the project asks for software");
            return false;
        }
        if (!DeviceHasVulkan())
        {
            Logger::Info("N2Engine Android player: the device has no Vulkan");
            return false;
        }
        return true;
#else
        return false;
#endif
    }

    constexpr const char *LogTag = "N2Engine";

    struct PlayerState
    {
        const Android::PlayerHooks &hooks;
        Android::AndroidHost *host = nullptr; // owned by the Window once the engine started
        bool engineStarted = false;
        bool engineFailed = false;
        bool resumed = false;
        bool hasWindow = false;
        bool ended = false;
        // The frame rate, logged every few seconds (the emulator smoke test and docs/android.html's device checklist read it)
        std::uint64_t frames = 0;
        std::uint64_t framesAtLastReport = 0;
        std::chrono::steady_clock::time_point lastReport{};
        // The profiler's recording (docs/profiler.html#web-mobile), and the game's name for its capture
        Diagnostics::DeviceProfile profile;
        std::string game;
    };

    /// A text the activity was started with (`am start --es name text`), if it was
    std::optional<std::string> IntentText(const android_app *app, const char *name)
    {
        // The player's thread is attached for as long as it runs (RunPlayer)
        JNIEnv *env = nullptr;
        if (app->activity->vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK ||
            env->PushLocalFrame(16) != 0)
        {
            return std::nullopt;
        }
        std::optional<std::string> text;
        const jobject activity = app->activity->javaGameActivity;
        const jmethodID getIntent = env->GetMethodID(env->GetObjectClass(activity), "getIntent", "()Landroid/content/Intent;");
        if (const jobject intent = getIntent != nullptr ? env->CallObjectMethod(activity, getIntent) : nullptr;
            intent != nullptr && env->ExceptionCheck() == JNI_FALSE)
        {
            const jmethodID getExtra =
                env->GetMethodID(env->GetObjectClass(intent), "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;");
            const jstring key = env->NewStringUTF(name);
            const auto value = getExtra != nullptr && key != nullptr
                                   ? static_cast<jstring>(env->CallObjectMethod(intent, getExtra, key))
                                   : nullptr;
            if (value != nullptr && env->ExceptionCheck() == JNI_FALSE)
            {
                if (const char *const characters = env->GetStringUTFChars(value, nullptr); characters != nullptr)
                {
                    text = characters;
                    env->ReleaseStringUTFChars(value, characters);
                }
            }
        }
        env->ExceptionClear(); // an intent that can't be read asks for nothing
        env->PopLocalFrame(nullptr);
        return text;
    }

    /**
     * The app's folder on the shared storage that `adb pull` reads without root: its files folder, but on Android 11 its media
     * folder. That version's shell is not in the group that may read Android/data (seen on its emulator; later ones are).
     */
    std::optional<std::filesystem::path> SharedFolder(const android_app *app)
    {
        std::optional<std::filesystem::path> folder;
        if (app->activity->externalDataPath != nullptr)
        {
            folder = app->activity->externalDataPath;
        }
        JNIEnv *env = nullptr;
        if (android_get_device_api_level() != 30 ||
            app->activity->vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK ||
            env->PushLocalFrame(16) != 0)
        {
            return folder;
        }
        const jobject activity = app->activity->javaGameActivity;
        const jmethodID getFolders = env->GetMethodID(env->GetObjectClass(activity), "getExternalMediaDirs", "()[Ljava/io/File;");
        const auto folders =
            getFolders != nullptr ? static_cast<jobjectArray>(env->CallObjectMethod(activity, getFolders)) : nullptr;
        if (folders != nullptr && env->ExceptionCheck() == JNI_FALSE && env->GetArrayLength(folders) > 0)
        {
            // An entry is null while that storage is not there
            if (const jobject file = env->GetObjectArrayElement(folders, 0); file != nullptr)
            {
                const jmethodID getPath = env->GetMethodID(env->GetObjectClass(file), "getAbsolutePath", "()Ljava/lang/String;");
                const auto path = getPath != nullptr ? static_cast<jstring>(env->CallObjectMethod(file, getPath)) : nullptr;
                if (path != nullptr && env->ExceptionCheck() == JNI_FALSE)
                {
                    if (const char *const characters = env->GetStringUTFChars(path, nullptr); characters != nullptr)
                    {
                        folder = characters;
                        env->ReleaseStringUTFChars(path, characters);
                    }
                }
            }
        }
        env->ExceptionClear();
        env->PopLocalFrame(nullptr);
        return folder;
    }

    void Report(const PlayerState &state, const Android::PlayerStatus status, const std::string_view message = {})
    {
        if (state.hooks.status)
        {
            state.hooks.status(status, message);
        }
    }

    /// "N2Engine Android player: <frames> frames, <fps> fps" every five seconds of running
    void CountFrame(PlayerState &state)
    {
        const auto now = std::chrono::steady_clock::now();
        if (state.frames++ == 0)
        {
            state.lastReport = now;
            Logger::Info("N2Engine Android player: first frame");
            Report(state, Android::PlayerStatus::FirstFrame);
            return;
        }
        const std::chrono::duration<double> elapsed = now - state.lastReport;
        if (elapsed.count() >= 5.0)
        {
            const double fps = static_cast<double>(state.frames - state.framesAtLastReport) / elapsed.count();
            Logger::Info(std::format("N2Engine Android player: {} frames, {:.1f} fps", state.frames, fps));
            state.framesAtLastReport = state.frames;
            state.lastReport = now;
        }
    }

    void LogToLogcat(const std::string_view message, const Logger::LogLevel level)
    {
        const int priority = level == Logger::LogLevel::Error ? ANDROID_LOG_ERROR
                             : level == Logger::LogLevel::Warn ? ANDROID_LOG_WARN
                                                               : ANDROID_LOG_INFO;
        __android_log_print(priority, LogTag, "%.*s", static_cast<int>(message.size()), message.data());
    }

    /// Whether the copy at dest is the APK's pack: the same size and the same last 64 KiB. A pack's index is at its end (a
    /// zip's central directory holds every file's CRC; a 7z's header is there too), so a changed game changes its tail.
    /// The asset is stored uncompressed (players/android/app/build.gradle: noCompress), so the seek is cheap
    bool SamePack(AAsset *asset, const std::filesystem::path &dest)
    {
        const auto size = static_cast<std::uintmax_t>(AAsset_getLength64(asset));
        std::error_code error;
        if (std::filesystem::file_size(dest, error) != size || error)
        {
            return false;
        }
        const std::size_t tail = static_cast<std::size_t>(std::min<std::uintmax_t>(size, 64 * 1024));
        std::vector<char> fromApk(tail);
        std::vector<char> fromCopy(tail);
        if (AAsset_seek64(asset, static_cast<off64_t>(size - tail), SEEK_SET) < 0)
        {
            return false;
        }
        std::size_t got = 0;
        while (got < tail)
        {
            const int read = AAsset_read(asset, fromApk.data() + got, tail - got);
            if (read <= 0)
            {
                return false;
            }
            got += static_cast<std::size_t>(read);
        }
        std::ifstream copy(dest, std::ios::binary);
        copy.seekg(static_cast<std::streamoff>(size - tail));
        copy.read(fromCopy.data(), static_cast<std::streamsize>(tail));
        return copy && fromApk == fromCopy;
    }

    /// game.n2pack from the APK's assets, copied to dest unless the copy there is the same pack (SamePack)
    bool ExtractPack(AAssetManager *assets, const std::filesystem::path &dest)
    {
        AAsset *probe = AAssetManager_open(assets, "game.n2pack", AASSET_MODE_RANDOM);
        if (probe == nullptr)
        {
            Logger::Error("The APK has no assets/game.n2pack (n2build puts the game's pack there)");
            return false;
        }
        const bool same = SamePack(probe, dest);
        AAsset_close(probe);
        if (same)
        {
            return true;
        }
        AAsset *asset = AAssetManager_open(assets, "game.n2pack", AASSET_MODE_STREAMING);
        if (asset == nullptr)
        {
            Logger::Error("The APK's assets/game.n2pack could not be opened");
            return false;
        }
        std::error_code error;
        std::filesystem::create_directories(dest.parent_path(), error);
        const auto partial = std::filesystem::path(dest).concat(".part");
        {
            std::ofstream out(partial, std::ios::binary | std::ios::trunc);
            std::vector<char> buffer(1 << 16);
            int read = 0;
            while ((read = AAsset_read(asset, buffer.data(), buffer.size())) > 0)
            {
                out.write(buffer.data(), read);
            }
            if (read < 0 || !out)
            {
                AAsset_close(asset);
                Logger::Error("Couldn't copy the game's pack out of the APK");
                return false;
            }
        }
        AAsset_close(asset);
        std::filesystem::rename(partial, dest, error);
        return !error;
    }

    /**
     * The app's native library folder (ApplicationInfo.nativeLibraryDir), where a game's plugin libraries are installed:
     * the folder this library was loaded from. The APK's libraries are files there only when the app extracts them
     * (useLegacyPackaging, which players/android sets for a game with plugins); otherwise no plugin is found. Empty when
     * the system does not say.
     */
    std::filesystem::path NativeLibraryDir()
    {
        Dl_info info{};
        if (dladdr(reinterpret_cast<const void *>(&NativeLibraryDir), &info) == 0 || info.dli_fname == nullptr)
        {
            return {};
        }
        const std::filesystem::path self = info.dli_fname;
        return self.is_absolute() ? self.parent_path() : std::filesystem::path{};
    }

    /// The project's first scene: its startupScene when it names one, else what assets/scene.lua builds. The project's
    /// other scenes are registered, for SceneManager.LoadScene (as players/desktop)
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
            std::unique_ptr<Scene> scene = file ? Scene::FromJSON(file->GetData(), true) : nullptr;
            if (scene == nullptr)
            {
                Logger::Error(std::format("The startup scene {} could not be read (see the log)", project.startupScene));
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

    bool StartEngine(android_app *app, PlayerState &state)
    {
        const std::filesystem::path files = app->activity->internalDataPath;
        Android::PlayerSource source{files / "game.n2pack", files / "game"};
        if (state.hooks.source)
        {
            auto chosen = state.hooks.source(app);
            if (!chosen)
            {
                Logger::Error(chosen.error());
                return false;
            }
            source = std::move(*chosen);
        }
        else if (!ExtractPack(app->activity->assetManager, source.pack))
        {
            return false;
        }
        const std::filesystem::path &projectDir = source.mountDir;
        auto mount = IO::Pack::Open(source.pack);
        if (!mount)
        {
            Logger::Error("The game's pack can't be read: " + mount.error());
            return false;
        }
        IO::Vfs::Instance().Mount(projectDir, std::move(*mount));
        const auto project = IO::ProjectFile::Load(projectDir);
        if (!project)
        {
            Logger::Error(project.error());
            return false;
        }

        Platform::HostPaths paths{projectDir, files / "user", app->activity->internalDataPath};
        auto host = std::make_unique<Android::AndroidHost>(app, paths);
        state.host = host.get();
        Application &application = Application::GetInstance();
        application.GetWindow().SetPlatformHost(std::move(host));
        const bool vulkan = ChooseVulkan(*project, state.hooks);
        Logger::Info(vulkan ? "N2Engine Android player: the Vulkan renderer" : "N2Engine Android player: the software renderer");
        application.Init({
            .projectPath = projectDir.string(),
            .physicsBackend = Config::ApplicationOptions::PhysicsBackend::AUTO,
            .renderBackend = vulkan ? Config::ApplicationOptions::RenderBackend::VULKAN : Config::ApplicationOptions::RenderBackend::SOFTWARE,
            .isHeadless = false,
        });
        if (!application.GetWindow().IsValid())
        {
            Logger::Error("No window or renderer: " + application.GetWindow().GetInitError());
            return false;
        }
        IO::ResourceUUID::Initialize(project->projectId);
        IO::ResourceLoader::Instance().Initialize(projectDir, project->UserDataPath(paths.userData));
        for (const std::string &problem : ApplyProjectSettings(project->settings))
        {
            Logger::Warn("Project settings: " + problem);
        }
        // The project's native plugins (build.plugins), before any script runs. Their libraries come from the app's own
        // native libraries only, never from the pack or the files folder, so a pack from elsewhere brings no code
        Plugins::PluginRegistry::Instance().SetPlatform(n2_platform{
            .struct_size = sizeof(n2_platform),
            .kind = N2_PLATFORM_ANDROID,
            .java_vm = app->activity->vm,
            .activity = app->activity->javaGameActivity,
            .window = nullptr,
            .view_controller = nullptr,
        });
        Plugins::LoadGamePlugins(*project, {.packageDirectory = NativeLibraryDir()});
        state.game = project->name;
        if (const auto options = IntentText(app, "n2.profile"))
        {
            if (const auto shared = SharedFolder(app))
            {
                state.profile.Begin(application, *options, *shared / "profile.n2prof");
            }
        }
        return StartGame(*project) && application.BeginRun();
    }

    /// StartEngine, reported: Starting, then Failed with the last error logged during it when it fails
    bool StartAndReport(android_app *app, PlayerState &state)
    {
        Report(state, Android::PlayerStatus::Starting);
        // The Logger delivers one line at a time under its lock, which unsubscribing takes too
        std::string lastError;
        const std::size_t capture = Logger::logEvent += [&lastError](const std::string_view message, const Logger::LogLevel level) {
            if (level == Logger::LogLevel::Error)
            {
                lastError = message;
            }
        };
        const bool started = StartEngine(app, state);
        Logger::logEvent -= capture;
        if (!started)
        {
            Report(state, Android::PlayerStatus::Failed,
                   lastError.empty() ? std::string_view("The game did not start (see the log)") : std::string_view(lastError));
        }
        return started;
    }

    void OnAppCommand(android_app *app, const int32_t command)
    {
        auto &state = *static_cast<PlayerState *>(app->userData);
        switch (command)
        {
        case APP_CMD_INIT_WINDOW:
            state.hasWindow = true;
            if (!state.engineStarted && !state.engineFailed)
            {
                state.engineStarted = StartAndReport(app, state);
                state.engineFailed = !state.engineStarted;
            }
            else if (state.host != nullptr)
            {
                state.host->OnWindowChanged();
                state.host->OnLifecycle(Platform::LifecycleEvent::SurfaceRecreated);
            }
            break;
        case APP_CMD_TERM_WINDOW:
            state.hasWindow = false;
            if (state.host != nullptr)
            {
                state.host->OnLifecycle(Platform::LifecycleEvent::SurfaceLost);
            }
            break;
        case APP_CMD_WINDOW_RESIZED:
        case APP_CMD_CONFIG_CHANGED:
        case APP_CMD_CONTENT_RECT_CHANGED:
            if (state.host != nullptr)
            {
                state.host->OnWindowChanged();
            }
            break;
        case APP_CMD_RESUME:
            state.resumed = true;
            state.lastReport = std::chrono::steady_clock::now(); // the time in the background is not frame time
            state.framesAtLastReport = state.frames;
            if (state.host != nullptr)
            {
                state.host->OnLifecycle(Platform::LifecycleEvent::Resumed);
            }
            break;
        case APP_CMD_PAUSE:
            state.resumed = false;
            if (state.host != nullptr)
            {
                state.host->OnLifecycle(Platform::LifecycleEvent::Paused);
            }
            break;
        case APP_CMD_GAINED_FOCUS:
        case APP_CMD_LOST_FOCUS:
            if (state.host != nullptr)
            {
                state.host->OnWindowFocus(command == APP_CMD_GAINED_FOCUS);
            }
            break;
        case APP_CMD_LOW_MEMORY:
            if (state.host != nullptr)
            {
                state.host->OnLifecycle(Platform::LifecycleEvent::LowMemory);
            }
            break;
        case APP_CMD_DESTROY:
            if (state.host != nullptr)
            {
                state.host->OnLifecycle(Platform::LifecycleEvent::QuitRequested);
            }
            break;
        default:
            break;
        }
    }

    /// Touches to the Touchscreen (the first finger is also the mouse), keys and gamepad buttons to the device
    void ProcessInput(android_app *app, PlayerState &state)
    {
        android_input_buffer *input = android_app_swap_input_buffers(app);
        if (input == nullptr || state.host == nullptr)
        {
            if (input != nullptr)
            {
                android_app_clear_motion_events(input);
                android_app_clear_key_events(input);
            }
            return;
        }
        Android::AndroidInputDevice &device = state.host->InputDevice();
        for (uint64_t i = 0; i < input->motionEventsCount; ++i)
        {
            const GameActivityMotionEvent &event = input->motionEvents[i];
            const int action = event.action & AMOTION_EVENT_ACTION_MASK;
            if ((event.source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK && event.pointerCount > 0)
            {
                const auto axis = [&event](const int32_t which) { return GameActivityPointerAxes_getAxisValue(&event.pointers[0], which); };
                device.Gamepads().OnAxes(event.deviceId, {.leftX = axis(AMOTION_EVENT_AXIS_X),
                                                          .leftY = axis(AMOTION_EVENT_AXIS_Y),
                                                          .rightX = axis(AMOTION_EVENT_AXIS_Z),
                                                          .rightY = axis(AMOTION_EVENT_AXIS_RZ),
                                                          .leftTrigger = std::max(axis(AMOTION_EVENT_AXIS_LTRIGGER), axis(AMOTION_EVENT_AXIS_BRAKE)),
                                                          .rightTrigger = std::max(axis(AMOTION_EVENT_AXIS_RTRIGGER), axis(AMOTION_EVENT_AXIS_GAS)),
                                                          .hatX = axis(AMOTION_EVENT_AXIS_HAT_X),
                                                          .hatY = axis(AMOTION_EVENT_AXIS_HAT_Y)});
                continue;
            }
            if (action == AMOTION_EVENT_ACTION_HOVER_ENTER || action == AMOTION_EVENT_ACTION_HOVER_MOVE)
            {
                // A mouse or stylus with nothing pressed: no touch
                const auto &pointer = event.pointers[0];
                device.Pointer().Hover({GameActivityPointerAxes_getX(&pointer), GameActivityPointerAxes_getY(&pointer)});
                continue;
            }
            const bool goesDown = action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_POINTER_DOWN;
            const bool goesUp = action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_POINTER_UP;
            if (!goesDown && !goesUp && action != AMOTION_EVENT_ACTION_MOVE && action != AMOTION_EVENT_ACTION_CANCEL)
            {
                continue; // hover leaving, scrolling, a mouse button's own events: nothing touches or lifts
            }
            if (action == AMOTION_EVENT_ACTION_DOWN)
            {
                device.Pointer().ReleaseAll(); // the first finger of a gesture: nothing else is on the screen
            }
            // Which pointer went down or up (the only one for DOWN and UP); the others are held
            const int changed = (event.action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
            for (uint32_t p = 0; p < event.pointerCount; ++p)
            {
                const auto &pointer = event.pointers[p];
                const Math::Vector2 position(GameActivityPointerAxes_getX(&pointer), GameActivityPointerAxes_getY(&pointer));
                const bool isChanged = static_cast<int>(p) == changed;
                if (action == AMOTION_EVENT_ACTION_CANCEL)
                {
                    Input::Touchscreen::Get().Cancel(pointer.id);
                    device.Pointer().Cancel(pointer.id);
                }
                else if (goesUp && isChanged)
                {
                    Input::Touchscreen::Get().Up(pointer.id, position);
                    device.Pointer().Up(pointer.id, position);
                }
                else
                {
                    Input::Touchscreen::Get().Down(pointer.id, position); // Down on a held finger moves it
                    if (goesDown && isChanged)
                    {
                        device.Pointer().Down(pointer.id, position);
                    }
                    else
                    {
                        device.Pointer().Move(pointer.id, position);
                    }
                }
            }
        }
        for (uint64_t i = 0; i < input->keyEventsCount; ++i)
        {
            const GameActivityKeyEvent &event = input->keyEvents[i];
            const bool down = event.action == AKEY_EVENT_ACTION_DOWN;
            device.OnKey(event.deviceId, event.keyCode, down, static_cast<unsigned int>(event.unicodeChar));
            if (down && event.keyCode == AKEYCODE_BACK)
            {
                state.host->OnLifecycle(Platform::LifecycleEvent::BackRequested);
            }
        }
        android_app_clear_motion_events(input);
        android_app_clear_key_events(input);
    }

    /// GameActivity's key filter: false hands a key back to the system, which then changes the volume, plays or
    /// pauses media, or opens the camera. With no filter (nullptr) GameActivity takes every key, and the volume
    /// buttons did nothing while a game ran. Back stays with the game (Escape; BackRequested).
    bool KeepKeyForGame(const GameActivityKeyEvent *event)
    {
        switch (event->keyCode)
        {
        case AKEYCODE_VOLUME_UP:
        case AKEYCODE_VOLUME_DOWN:
        case AKEYCODE_VOLUME_MUTE:
        case AKEYCODE_MUTE:
        case AKEYCODE_MEDIA_PLAY:
        case AKEYCODE_MEDIA_PAUSE:
        case AKEYCODE_MEDIA_PLAY_PAUSE:
        case AKEYCODE_MEDIA_NEXT:
        case AKEYCODE_MEDIA_PREVIOUS:
        case AKEYCODE_MEDIA_STOP:
        case AKEYCODE_HEADSETHOOK:
        case AKEYCODE_CAMERA:
        case AKEYCODE_POWER:
            return false;
        default:
            return true;
        }
    }
}

namespace N2Engine::Android
{
    void RunPlayer(android_app *app, const PlayerHooks &hooks)
    {
        // Until the end: the game's thread is a Java thread, which a native plugin's calls into Java need. Android ends a
        // process whose thread ends attached. The activity's global reference outlives this function, but a plugin that
        // is still loaded must not get it after that
        struct JavaThread
        {
            JavaVM *vm;
            bool attached;
            ~JavaThread()
            {
                Plugins::PluginRegistry::Instance().SetPlatform(std::nullopt);
                if (attached)
                {
                    vm->DetachCurrentThread();
                }
            }
        };
        JNIEnv *env = nullptr;
        JavaVM *const vm = app->activity->vm;
        const bool wasAttached = vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_OK;
        const JavaThread javaThread{vm, !wasAttached && vm->AttachCurrentThread(&env, nullptr) == JNI_OK};

        PlayerState state{.hooks = hooks};
        app->userData = &state;
        app->onAppCmd = OnAppCommand;
        Logger::logEvent += LogToLogcat;
        // Keys go to the game, the back button included (Escape; BackRequested), but not the volume, media, camera
        // and power keys: those stay the system's (KeepKeyForGame)
        android_app_set_key_event_filter(app, KeepKeyForGame);
        android_app_set_motion_event_filter(app, nullptr);
        // GameActivity reports only X and Y until it is asked for the others: the right stick, the triggers and the D-pad
        for (const int32_t axis : {AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, AMOTION_EVENT_AXIS_LTRIGGER, AMOTION_EVENT_AXIS_RTRIGGER,
                                   AMOTION_EVENT_AXIS_BRAKE, AMOTION_EVENT_AXIS_GAS, AMOTION_EVENT_AXIS_HAT_X, AMOTION_EVENT_AXIS_HAT_Y})
        {
            GameActivityPointerAxes_enableAxis(axis);
        }

        Application &application = Application::GetInstance();
        while (!app->destroyRequested)
        {
            const bool running = state.engineStarted && state.resumed && state.hasWindow && !state.ended;
            if (running)
            {
                application.WaitForFrame(); // before the input is read, so that the frame has the newest
            }
            // Block in the background (nothing to draw); poll and go on in the foreground
            int events = 0;
            android_poll_source *source = nullptr;
            while (ALooper_pollOnce(running ? 0 : -1, nullptr, &events, reinterpret_cast<void **>(&source)) >= 0)
            {
                if (source != nullptr)
                {
                    source->process(app, source);
                }
                if (app->destroyRequested || (!running && state.engineStarted && state.resumed && state.hasWindow))
                {
                    break;
                }
            }
            ProcessInput(app, state);
            if (state.engineStarted && state.resumed && state.hasWindow && !state.ended)
            {
                if (!application.RunFrame())
                {
                    state.ended = true;
                    GameActivity_finish(app->activity);
                }
                else
                {
                    state.host->InputDevice().EndFrame();
                    CountFrame(state);
                    state.profile.Update(application, state.game);
                }
            }
        }
        if (state.engineStarted)
        {
            state.profile.Update(application, state.game, true);
            application.EndRun();
            Report(state, PlayerStatus::Ended);
        }
    }
}

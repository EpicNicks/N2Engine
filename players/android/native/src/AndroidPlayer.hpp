#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

#include <engine/io/ProjectFile.hpp>

struct android_app;

namespace N2Engine::Android
{
    /// The game to run: its pack, and the folder to mount it at (where the game's folder would be)
    struct PlayerSource
    {
        std::filesystem::path pack;
        std::filesystem::path mountDir;
    };

    /// How far the player is: the engine is starting, it drew its first frame, the start failed, or a started game ended
    enum class PlayerStatus
    {
        Starting,
        FirstFrame,
        Failed,
        Ended,
    };

    /**
     * What a host app changes about the player (docs/android.html#player). Every hook is optional and runs on the
     * player's thread, the one RunPlayer was called on.
     */
    struct PlayerHooks
    {
        /// Which pack to mount, and where; an error is logged and fails the start. Empty: assets/game.n2pack of the APK,
        /// copied to the app's files folder
        std::function<std::expected<PlayerSource, std::string>(android_app *)> source;
        /// Whether this project asks for Vulkan (asked only in a build with the Vulkan renderer). Empty: yes
        std::function<bool(const IO::ProjectFile &)> wantsVulkan;
        /// Progress, for a host that reports it. message is empty except with Failed, where it holds the last error
        /// logged during the start
        std::function<void(PlayerStatus, std::string_view message)> status;
    };

    /**
     * The player's android_main: runs the activity's event loop until the activity is destroyed. The engine starts when
     * the first window arrives, then runs one frame per loop turn while the app is in the foreground (the OS owns the
     * loop: Application::BeginRun, RunFrame, EndRun). Once per process: the engine's Application is a singleton.
     */
    void RunPlayer(android_app *app, const PlayerHooks &hooks);
}

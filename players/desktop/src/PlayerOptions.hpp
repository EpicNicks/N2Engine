#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/config/ApplicationOptions.hpp"
#include "engine/diagnostics/ProfileOptions.hpp"

namespace N2Engine::Player
{
    using RenderBackend = Config::ApplicationOptions::RenderBackend;

    /// The desktop player's command line (players/desktop; docs/build-targets.html#player). Parsed without touching the
    /// engine, so the rules are unit tested (tests/players).
    struct PlayerOptions
    {
        /// The game's folder (project.n2proj and assets/). Empty: the caller's default (the "game" folder beside the
        /// executable in a package).
        std::filesystem::path projectDir;
        RenderBackend renderBackend = RenderBackend::SOFTWARE;
        /// --renderer was given: it wins over the config file and the project, and has no fallback
        bool rendererGiven = false;
        /// --config: the player config file to use instead of user://player.json; it must exist
        std::optional<std::filesystem::path> configFile;
        /// Log lines on stdout in a Release build too (Application::Init installs the console only under N2ENGINE_DEBUG)
        bool consoleLog = false;
        /// Run this many frames, then quit as if the window closed (smoke runs). Absent: until the window closes.
        std::optional<int> frames;
        /// No window: the software renderer draws offscreen (a machine with no display or no GPU, such as a CI runner)
        bool headless = false;
        /// --scene: the res:// path of the scene to start with, in place of the project's startupScene
        std::string scene;
        /// --fixed-fps: every frame advances the game by 1/N seconds, however long it took: two runs do the same work
        std::optional<int> fixedFps;
        /// --input: a file of input the game gets in place of the keyboard and mouse (Input::InputScript)
        std::optional<std::filesystem::path> inputFile;
        /// --profile and what goes with it; `frames` then counts recorded frames
        Diagnostics::ProfileOptions profile;
        bool help = false;
    };

    /// The usage text, for --help and after a bad command line
    std::string PlayerUsage(std::string_view programName);

    /// Parses the arguments after the program name. An error names the bad argument; the caller prints it with the usage.
    std::expected<PlayerOptions, std::string> ParsePlayerArguments(std::span<const std::string_view> args);

    /// The extension of a game's pack (a zip or 7z file; docs/packs.html): n2build writes game.n2pack beside the player
    inline constexpr std::string_view PackExtension = ".n2pack";

    /// Where the game is: its folder, and the pack to mount there (empty for a folder on disk)
    struct GameLocation
    {
        /// The folder the engine opens as the project; with a pack, a path inside no real folder, where the pack is mounted
        std::filesystem::path projectDir;
        std::filesystem::path pack;
    };

    /**
     * The game a player runs, from its folder argument (or the default "game" folder beside it): a folder on disk; a pack
     * named directly (game.n2pack, mounted at "game" beside it); or, when the folder is not there, the pack beside it with
     * the same name and .n2pack. A folder that exists wins over a pack (a developer's unpacked game).
     */
    GameLocation ResolveGame(const std::filesystem::path &folderOrPack,
                             const std::function<bool(const std::filesystem::path &)> &isDirectory,
                             const std::function<bool(const std::filesystem::path &)> &isFile);

    /// Where the player looks for the libraries of the game's native plugins; an empty folder is not looked at
    struct PluginFolders
    {
        /// A packaged game: the executable's folder, which holds the libraries themselves
        std::filesystem::path packageDirectory;
        /// A project folder run as it is: the libraries are in its plugins/<name>/bin/<system>-<arch>/
        std::filesystem::path projectDirectory;
    };

    /**
     * Where a game's plugin libraries are (docs/scripting-lua.html#native-plugins-folders). A packaged game is a pack, or
     * the "game" folder beside the executable: its libraries are beside the executable and nowhere else, never inside
     * what holds the game's files. Any other folder is a project, with its own plugins folder; what is beside the
     * executable is not part of it.
     *
     * executableDir is the executable's folder as the system says it, empty when it does not: a packaged game then has
     * nowhere to look. defaultGameDir is the folder the player takes without an argument, which then rests on a guess at
     * the executable's folder (argv0). A game in it is packaged too, so the default game is not taken for a project when
     * executableDir is unknown. If the guess is wrong as well (argv0 a bare name found on the PATH), a package's game
     * folder that is named by hand is not recognised, and is treated as a project.
     */
    PluginFolders ResolvePluginFolders(const GameLocation &game, const std::filesystem::path &executableDir,
                                       const std::filesystem::path &defaultGameDir);

    /// "OpenGL", "Vulkan" or "software", for the window title and messages
    std::string_view RenderBackendTitle(RenderBackend backend);
}

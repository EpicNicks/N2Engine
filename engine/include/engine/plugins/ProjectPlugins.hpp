#pragma once

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

#include "engine/plugins/PluginRegistry.hpp"

namespace N2Engine::IO
{
    struct ProjectFile;
}

namespace N2Engine::Plugins
{
    /// The most plugins a project may list
    inline constexpr std::size_t MaxProjectPlugins = 64;

    /**
     * The plugins a project lists in "build": {"plugins": ["name", ...]}, in that order; none when the file has no such
     * key. An error names the key: "build" not an object, the list not an array of plugin names (letters, digits, '-' and
     * '_', at most 64), a reserved name (PluginRegistry::ReservedNameReason, which the error gives), a name listed twice
     * (compared without ASCII case, as the folders are on Windows) or more than MaxProjectPlugins.
     */
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> ReadProjectPluginList(const IO::ProjectFile &project);

    /**
     * The target whose settings count here: what n2build wrote into a package's project ("build": {"packagedTarget":
     * "..."}), else this system's own ("windows", "linux", "macos", "android", "ios", "web").
     */
    [[nodiscard]] std::string PluginSettingsTarget(const IO::ProjectFile &project);

    /**
     * What the project sets for a plugin on that target: build.targets.<target>.pluginSettings.<plugin> over
     * build.pluginSettings.<plugin>. n2build checks them when it builds a package; here a value that is not text, or that has
     * a zero character in it, is left out with a warning.
     */
    [[nodiscard]] PluginSettings ReadPluginSettings(const IO::ProjectFile &project, std::string_view plugin,
                                                    std::string_view target);

    /// "<system>-<arch>" for this build ("windows-x86_64", "linux-x86_64", "linux-arm64", "macos-arm64", ...): the folder
    /// under plugins/<name>/bin/ its libraries are in. Empty where the platform loads no libraries (the web, iOS).
    [[nodiscard]] std::string_view PluginPlatformFolder();

    /// The file name of a plugin's library, as CMake names a MODULE library: "<name>.dll" on Windows, else "lib<name>.so"
    [[nodiscard]] std::string PluginLibraryFileName(std::string_view name);

    /// A plugin linked into the program (the web, iOS): its project name and its entry n2_plugin_init_<name>
    struct LinkedPlugin
    {
        std::string_view name;
        n2_plugin_init_function init = nullptr;
    };

    /**
     * Where a project's plugins may come from, looked at in this order. A library is only ever loaded from these real
     * folders, never through a mounted pack or a res:// or user:// path.
     */
    struct PluginSources
    {
        /// Plugins linked into the program
        std::span<const LinkedPlugin> linked;
        /// A packaged game: the folder of the executable, holding the libraries themselves. Empty: not looked at.
        std::filesystem::path packageDirectory;
        /// A project folder: libraries are in plugins/<name>/bin/<PluginPlatformFolder()>/, and one whose real path (links
        /// and junctions followed) is not inside plugins/<name>/ is refused. Empty: not looked at.
        std::filesystem::path projectDirectory;
        /// Whose settings the plugins read (ReadPluginSettings, for PluginSettingsTarget). Null: none are set.
        const IO::ProjectFile *project = nullptr;
    };

    struct PluginFailure
    {
        std::string name;
        std::string reason;
    };

    struct PluginLoadReport
    {
        /// The listed plugins that are loaded now (the ones an earlier call loaded included)
        std::vector<std::string> loaded;
        std::vector<PluginFailure> failed;
        /// The ones of a project folder that are for other systems, with what they are for: nothing is wrong with them
        std::vector<PluginFailure> notForThisPlatform;
    };

    /**
     * Loads each named plugin into PluginRegistry from the first source that has it. A plugin must call itself by the name
     * it was listed under. One that fails is reported with the reason and the others are still loaded; nothing is logged
     * for a failure, so the caller says it. In a project folder a plugin whose n2plugin.json names the targets it is for
     * ("platforms"), and not this one, is not looked for and is no failure. The caller decides whether a plugin may be loaded at all: this runs native
     * code. Main thread only.
     */
    [[nodiscard]] PluginLoadReport LoadProjectPlugins(std::span<const std::string> names, const PluginSources &sources);

    /**
     * What a player does before any of the game's scripts run: reads the project's list and loads each plugin from the
     * sources, with the project's settings. A list that can't be read, and each plugin that can't be loaded, is logged as an
     * error with the reason, and the game goes on without it (a script's Plugins.Get gives nil). A plugin for other systems
     * is a line at info level. A project that lists none logs nothing. Only a
     * player calls this, since it runs the native code a project names without asking: the editor host loads through
     * LoadProjectPlugins, and only when started with --allow-plugins. Main thread only.
     */
    PluginLoadReport LoadGamePlugins(const IO::ProjectFile &project, const PluginSources &sources);
}

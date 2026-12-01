#pragma once

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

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
    };

    /**
     * Loads each named plugin into PluginRegistry from the first source that has it. A plugin must call itself by the name
     * it was listed under. One that fails is reported with the reason and the others are still loaded; nothing is logged
     * for a failure, so the caller says it. The caller decides whether a plugin may be loaded at all: this runs native
     * code. Main thread only.
     */
    [[nodiscard]] PluginLoadReport LoadProjectPlugins(std::span<const std::string> names, const PluginSources &sources);

    /**
     * What a player does before any of the game's scripts run: reads the project's list and loads each plugin from the
     * sources. A list that can't be read, and each plugin that can't be loaded, is logged as an error with the reason,
     * and the game goes on without it (a script's Plugins.Get gives nil). A project that lists none logs nothing. Only a
     * player calls this, since it runs the native code a project names without asking: the editor host loads through
     * LoadProjectPlugins, and only when started with --allow-plugins. Main thread only.
     */
    PluginLoadReport LoadGamePlugins(const IO::ProjectFile &project, const PluginSources &sources);
}

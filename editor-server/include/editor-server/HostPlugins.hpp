#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace N2Engine::IO
{
    struct ProjectFile;
}

namespace N2Engine::Editor
{
    /**
     * The editor host's gate for a project's native plugins (issue #480, protocol 1.37.0;
     * docs/logging-and-editor.html#host-plugins). A plugin is arbitrary native code in a process that otherwise sandboxes
     * project Lua, so a host loads none unless whoever started it said so (--allow-plugins). The gate is decided once,
     * from the command line and the kind of host, and nothing a client sends reaches it.
     */
    enum class HostPluginGate
    {
        /// A host that runs scripts (--play), started with --allow-plugins and not read-only: the listed plugins load
        Open,
        /// --read-only: never loads a plugin, with or without --allow-plugins
        ReadOnly,
        /// Started without --allow-plugins
        NotAllowed,
        /// Allowed, but the host runs no scripts (a host that edits), so it loads none
        NoScripts,
    };

    /// What the gate is decided from; every default is the closed one
    struct HostPluginMode
    {
        /// --allow-plugins
        bool allowPlugins = false;
        /// --read-only
        bool readOnly = false;
        /// Whether this host runs the project's scripts (--play)
        bool runsScripts = false;
    };

    /// The first that applies of ReadOnly, NotAllowed and NoScripts; Open when none does
    [[nodiscard]] HostPluginGate DecideHostPluginGate(const HostPluginMode &mode);
    /// "open", "readOnly", "notAllowed" or "noScripts": PluginsInfo's gate
    [[nodiscard]] std::string_view HostPluginGateName(HostPluginGate gate);
    /// Why a closed gate loads nothing, as one sentence without a full stop; empty for Open
    [[nodiscard]] std::string_view HostPluginGateReason(HostPluginGate gate);

    /// One plugin the project lists
    struct HostPlugin
    {
        std::string name;
        bool loaded = false;
        /// What a loaded plugin calls its version (valid UTF-8, cut to 100 bytes)
        std::string version;
        /// Why it was left out, in words that name no path or text of the host's: safe for any client. Empty if loaded.
        std::string reason;
        /// The loader's own message, which may name host paths: for the host's log and a local client. Empty when the
        /// gate was closed (reason says it all) or the plugin loaded.
        std::string detail;
    };

    /// What a host did about its project's plugins
    struct HostPlugins
    {
        bool allowed = false;
        HostPluginGate gate = HostPluginGate::NotAllowed;
        /// Why build.plugins could not be read (it names the key, never a host path); plugins is then empty
        std::string listError;
        /// In the project's order
        std::vector<HostPlugin> plugins;
    };

    /**
     * Reads the project's build.plugins and, only when the gate is open, loads each listed plugin from
     * <projectDirectory>/plugins/<name>/bin/<system>-<arch>/ and nowhere else (no package folder, no linked list). With a
     * closed gate nothing on disk is looked at and no library is touched. A plugin that fails leaves the others to load.
     * Never throws for a plugin that can't be loaded; logs nothing (LogHostPlugins does). Main thread, and before any
     * script runs: a loaded plugin stays loaded until the process ends.
     */
    [[nodiscard]] HostPlugins LoadHostPlugins(const IO::ProjectFile &project,
                                              const std::filesystem::path &projectDirectory, const HostPluginMode &mode);

    /// Says in the host's log (Admin lines: they may name host paths) which plugins loaded, which were left out and why.
    /// Nothing for a project that lists none.
    void LogHostPlugins(const HostPlugins &plugins);

    /// GetPlugins's PluginsInfo. A local client gets the loader's own message as a failed plugin's reason; every other
    /// client the path-free one.
    [[nodiscard]] nlohmann::json HostPluginsInfo(const HostPlugins &plugins, bool localClient);
}

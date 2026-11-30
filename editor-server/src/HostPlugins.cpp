#include "editor-server/HostPlugins.hpp"

#include <exception>
#include <format>
#include <span>
#include <system_error>
#include <utility>

#include "engine/io/ProjectFile.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/ProjectPlugins.hpp"

#include "editor-server/EditorServer.hpp"
#include "editor-server/ServerLog.hpp"

namespace N2Engine::Editor
{
    namespace
    {
        constexpr std::size_t MaxVersionBytes = 100;
        constexpr std::size_t MaxDetailBytes = 1000;

        /// Text that came from a plugin, a path or the system, made safe for JSON and one log line: bytes that aren't
        /// UTF-8 (a Windows system message or path in the ANSI code page) become U+FFFD, control characters '?', and it is
        /// cut to maxBytes
        std::string SafeText(const std::string &text, const std::size_t maxBytes)
        {
            const std::string quoted =
                nlohmann::json(text).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            return EditorServer::SanitizeForLog(nlohmann::json::parse(quoted).get<std::string>(), maxBytes);
        }

        /// Why a plugin that did not load did not, naming only paths relative to the project
        std::string PublicReason(const std::string &name, const std::filesystem::path &projectDirectory)
        {
            const std::string_view platform = Plugins::PluginPlatformFolder();
            if (platform.empty() || !Plugins::PluginRegistry::LoadsLibraries())
            {
                return "this platform loads no plugin libraries";
            }
            const std::string file = Plugins::PluginLibraryFileName(name);
            std::error_code error;
            if (projectDirectory.empty() ||
                !std::filesystem::is_regular_file(projectDirectory / "plugins" / name / "bin" / platform / file, error))
            {
                return std::format("no library plugins/{}/bin/{}/{} in the project", name, platform, file);
            }
            return "the library could not be loaded or the plugin refused to start (the host's log says why)";
        }

        void LoadListed(HostPlugin &plugin, const std::filesystem::path &projectDirectory)
        {
            // One name at a time, so that whatever one throws (a path the system can't convert) leaves the others
            try
            {
                const Plugins::PluginLoadReport report = Plugins::LoadProjectPlugins(
                    std::span<const std::string>(&plugin.name, 1), {.projectDirectory = projectDirectory});
                if (!report.loaded.empty())
                {
                    plugin.loaded = true;
                    if (const Plugins::Plugin *loaded = Plugins::PluginRegistry::Instance().Find(plugin.name))
                    {
                        plugin.version = SafeText(loaded->version, MaxVersionBytes);
                    }
                    return;
                }
                if (!report.failed.empty())
                {
                    plugin.detail = SafeText(report.failed.front().reason, MaxDetailBytes);
                }
                plugin.reason = PublicReason(plugin.name, projectDirectory);
            }
            catch (const std::exception &e)
            {
                plugin.detail = SafeText(e.what(), MaxDetailBytes);
                plugin.reason = "the library could not be loaded (the host's log says why)";
            }
        }
    }

    HostPluginGate DecideHostPluginGate(const HostPluginMode &mode)
    {
        if (mode.readOnly)
        {
            return HostPluginGate::ReadOnly;
        }
        if (!mode.allowPlugins)
        {
            return HostPluginGate::NotAllowed;
        }
        return mode.runsScripts ? HostPluginGate::Open : HostPluginGate::NoScripts;
    }

    std::string_view HostPluginGateName(const HostPluginGate gate)
    {
        switch (gate)
        {
        case HostPluginGate::Open: return "open";
        case HostPluginGate::ReadOnly: return "readOnly";
        case HostPluginGate::NotAllowed: return "notAllowed";
        case HostPluginGate::NoScripts: return "noScripts";
        }
        return "notAllowed";
    }

    std::string_view HostPluginGateReason(const HostPluginGate gate)
    {
        switch (gate)
        {
        case HostPluginGate::Open: return "";
        case HostPluginGate::ReadOnly: return "a --read-only host never loads plugins";
        case HostPluginGate::NotAllowed: return "the host was started without --allow-plugins";
        case HostPluginGate::NoScripts:
            return "this host edits the project and runs no scripts, so it loads no plugins (a play host started with "
                   "--allow-plugins does)";
        }
        return "";
    }

    HostPlugins LoadHostPlugins(const IO::ProjectFile &project, const std::filesystem::path &projectDirectory,
                                const HostPluginMode &mode)
    {
        HostPlugins result;
        result.allowed = mode.allowPlugins;
        result.gate = DecideHostPluginGate(mode);

        auto names = Plugins::ReadProjectPluginList(project);
        if (!names)
        {
            result.listError = std::move(names.error());
            return result;
        }
        for (std::string &name : *names)
        {
            HostPlugin plugin;
            plugin.name = std::move(name);
            if (result.gate == HostPluginGate::Open)
            {
                LoadListed(plugin, projectDirectory);
            }
            else
            {
                plugin.reason = HostPluginGateReason(result.gate);
            }
            result.plugins.push_back(std::move(plugin));
        }
        return result;
    }

    void LogHostPlugins(const HostPlugins &plugins)
    {
        if (!plugins.listError.empty())
        {
            ServerLog::Warn("No native plugin of the project is loaded: " + plugins.listError);
            return;
        }
        if (plugins.plugins.empty())
        {
            return;
        }
        if (plugins.gate != HostPluginGate::Open)
        {
            std::string names;
            for (const HostPlugin &plugin : plugins.plugins)
            {
                names += (names.empty() ? "" : ", ") + plugin.name;
            }
            const std::string line =
                std::format("Native plugins left out: {}: {}", names, HostPluginGateReason(plugins.gate));
            // A host that edits with the flag is how an editor starts every host once plugins are trusted: nothing to warn
            if (plugins.gate == HostPluginGate::NoScripts)
            {
                ServerLog::Info(line);
            }
            else
            {
                ServerLog::Warn(line);
            }
            return;
        }
        for (const HostPlugin &plugin : plugins.plugins)
        {
            if (plugin.loaded)
            {
                ServerLog::Info(std::format("Native plugin {} of the project is loaded (--allow-plugins)", plugin.name));
            }
            else
            {
                ServerLog::Warn(std::format("Native plugin {} left out: {}", plugin.name,
                                            plugin.detail.empty() ? plugin.reason : plugin.detail));
            }
        }
    }

    nlohmann::json HostPluginsInfo(const HostPlugins &plugins, const bool localClient)
    {
        nlohmann::json list = nlohmann::json::array();
        for (const HostPlugin &plugin : plugins.plugins)
        {
            nlohmann::json entry{{"name", plugin.name}, {"loaded", plugin.loaded}};
            if (plugin.loaded)
            {
                entry["version"] = plugin.version;
            }
            else
            {
                entry["reason"] = localClient && !plugin.detail.empty() ? plugin.detail : plugin.reason;
            }
            list.push_back(std::move(entry));
        }
        nlohmann::json info{{"allowed", plugins.allowed},
                            {"gate", std::string(HostPluginGateName(plugins.gate))},
                            {"reason", std::string(HostPluginGateReason(plugins.gate))},
                            {"plugins", std::move(list)}};
        if (!plugins.listError.empty())
        {
            info["listError"] = plugins.listError;
        }
        return info;
    }
}

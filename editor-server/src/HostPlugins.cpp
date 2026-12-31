#include "editor-server/HostPlugins.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <fstream>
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

        /**
         * The required keys of plugins/<name>/n2plugin.json's "settings" that the project does not set for this system. A
         * manifest that can't be read, or is not what n2build takes, says nothing here: a build reports it
         * (tools/n2build/lib/plugin-settings.mjs, which has the same rule for what is required).
         */
        std::vector<std::string> MissingSettings(const IO::ProjectFile &project, const std::filesystem::path &projectDirectory,
                                                 const std::string &name)
        {
            std::vector<std::string> missing;
            std::ifstream file(projectDirectory / "plugins" / name / "n2plugin.json", std::ios::binary);
            const nlohmann::json manifest = file ? nlohmann::json::parse(file, nullptr, false) : nlohmann::json();
            const auto declared = manifest.is_object() ? manifest.find("settings") : manifest.end();
            if (!manifest.is_object() || declared == manifest.end() || !declared->is_object())
            {
                return missing;
            }
            const std::string target = Plugins::PluginSettingsTarget(project);
            const Plugins::PluginSettings values = Plugins::ReadPluginSettings(project, name, target);
            for (const auto &[key, setting] : declared->items())
            {
                if (!setting.is_object() || values.contains(key))
                {
                    continue;
                }
                const auto optional = setting.find("optional");
                const auto platforms = setting.find("platforms");
                const bool needed =
                    !(optional != setting.end() && optional->is_boolean() && optional->get<bool>()) &&
                    (platforms == setting.end() || !platforms->is_array() ||
                     std::find(platforms->begin(), platforms->end(), nlohmann::json(target)) != platforms->end());
                if (!needed)
                {
                    continue;
                }
                const auto description = setting.find("description");
                const std::string about =
                    description != setting.end() && description->is_string() ? description->get<std::string>() : std::string();
                missing.push_back(SafeText(about.empty() ? key : std::format("{} ({})", key, about), MaxDetailBytes));
            }
            return missing;
        }

        void LoadListed(HostPlugin &plugin, const IO::ProjectFile &project, const std::filesystem::path &projectDirectory)
        {
            // One name at a time, so that whatever one throws (a path the system can't convert) leaves the others
            try
            {
                const Plugins::PluginLoadReport report = Plugins::LoadProjectPlugins(
                    std::span<const std::string>(&plugin.name, 1), {.projectDirectory = projectDirectory, .project = &project});
                if (!report.loaded.empty())
                {
                    plugin.loaded = true;
                    if (const Plugins::Plugin *loaded = Plugins::PluginRegistry::Instance().Find(plugin.name))
                    {
                        plugin.version = SafeText(loaded->version, MaxVersionBytes);
                    }
                    plugin.missingSettings = MissingSettings(project, projectDirectory, plugin.name);
                    return;
                }
                if (!report.notForThisPlatform.empty())
                {
                    plugin.otherPlatform = true;
                    plugin.reason = SafeText(report.notForThisPlatform.front().reason, MaxDetailBytes);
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
        return HostPluginGate::Open;
    }

    std::string_view HostPluginGateName(const HostPluginGate gate)
    {
        switch (gate)
        {
        case HostPluginGate::Open: return "open";
        case HostPluginGate::ReadOnly: return "readOnly";
        case HostPluginGate::NotAllowed: return "notAllowed";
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
        }
        return "";
    }

    HostPlugins LoadHostPlugins(const IO::ProjectFile &project, const std::filesystem::path &projectDirectory,
                                const HostPluginMode &mode)
    {
        HostPlugins result;
        result.allowed = mode.allowPlugins;
        result.gate = DecideHostPluginGate(mode);
        result.plays = mode.plays;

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
                LoadListed(plugin, project, projectDirectory);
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
            ServerLog::Warn(std::format("Native plugins left out: {}: {}", names, HostPluginGateReason(plugins.gate)));
            return;
        }
        for (const HostPlugin &plugin : plugins.plugins)
        {
            if (plugin.loaded)
            {
                ServerLog::Info(std::format("Native plugin {} of the project is loaded (--allow-plugins)", plugin.name));
                for (const std::string &setting : plugin.missingSettings)
                {
                    if (plugins.plays)
                    {
                        ServerLog::PublicWarn(std::format(
                            "The native plugin '{0}' needs the setting {1}, and the project does not set it: "
                            "build.pluginSettings.{0} in project.n2proj, or that of one target. The game runs without it, and "
                            "a build stops there.",
                            plugin.name, setting));
                    }
                }
            }
            else if (plugin.otherPlatform)
            {
                ServerLog::Info(std::format("Native plugin {} left out: {}", plugin.name, plugin.reason));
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

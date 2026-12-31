#include "engine/plugins/ProjectPlugins.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

#include "engine/Logger.hpp"
#include "engine/io/ProjectFile.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/plugins/PluginRegistry.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        bool EqualIgnoringAsciiCase(const std::string_view a, const std::string_view b)
        {
            const auto lower = [](const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
            return std::ranges::equal(a, b, [&lower](const char x, const char y) { return lower(x) == lower(y); });
        }

        /// Whether two names of a path are the same: without ASCII case on Windows, whose folders compare so
        bool SameName(const std::filesystem::path &a, const std::filesystem::path &b)
        {
#ifdef _WIN32
            const auto lower = [](const wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c; };
            return std::ranges::equal(a.native(), b.native(),
                                      [&lower](const wchar_t x, const wchar_t y) { return lower(x) == lower(y); });
#else
            return a.native() == b.native();
#endif
        }

        /// Whether `path` lies under `folder`, name by name (both canonical)
        bool IsUnder(const std::filesystem::path &path, const std::filesystem::path &folder)
        {
            auto inside = path.begin();
            for (const std::filesystem::path &part : folder)
            {
                if (inside == path.end() || !SameName(*inside, part))
                {
                    return false;
                }
                ++inside;
            }
            return inside != path.end();
        }

        /**
         * The real path of a library found in the project's plugins/<name>/bin/<system>-<arch>/, or why it is refused: a
         * symbolic link or a junction anywhere from plugins/ down (the folder, bin/, the file) may lead elsewhere, and a
         * plugin is loaded only from inside its own folder. The project folder itself may be reached through a link.
         */
        std::expected<std::filesystem::path, std::string> ProjectLibrary(const std::filesystem::path &projectDirectory,
                                                                         const std::string &name,
                                                                         const std::filesystem::path &candidate)
        {
            std::error_code error;
            const std::filesystem::path project = std::filesystem::canonical(projectDirectory, error);
            if (error)
            {
                return std::unexpected(std::format("the project folder {} can't be resolved: {}",
                                                   IO::PathToUtf8(projectDirectory), error.message()));
            }
            const std::filesystem::path library = std::filesystem::canonical(candidate, error);
            if (error)
            {
                return std::unexpected(
                    std::format("{} can't be resolved: {}", IO::PathToUtf8(candidate), error.message()));
            }
            if (!IsUnder(library, project / "plugins" / name))
            {
                return std::unexpected(std::format(
                    "{} leads outside the project's plugins/{}/ folder, to {} (a symbolic link or junction); a plugin is "
                    "loaded only from inside its own folder",
                    IO::PathToUtf8(candidate), name, IO::PathToUtf8(library)));
            }
            return library;
        }

        /// The loaded plugin or why there is none
        std::expected<const Plugin *, std::string> LoadOne(const std::string &name, const PluginSources &sources)
        {
            PluginRegistry &registry = PluginRegistry::Instance();
            if (const Plugin *plugin = registry.Find(name))
            {
                return plugin;
            }
            PluginSettings settings;
            if (sources.project != nullptr)
            {
                settings = ReadPluginSettings(*sources.project, name, PluginSettingsTarget(*sources.project));
            }
            for (const LinkedPlugin &linked : sources.linked)
            {
                if (linked.name == name)
                {
                    return registry.Register(linked.init, name, std::move(settings));
                }
            }
            if (!PluginRegistry::LoadsLibraries() || PluginPlatformFolder().empty())
            {
                return std::unexpected(std::string(
                    "this platform loads no plugin libraries, and the plugin is not linked into the program"));
            }

            const std::string file = PluginLibraryFileName(name);
            std::string looked;
            // PathToUtf8: a folder the code page can't spell (generic_string would throw on Windows) is still named
            const auto lookedAt = [&looked](const std::filesystem::path &candidate)
            { looked += std::format("{}{}", looked.empty() ? "" : " or ", IO::PathToUtf8(candidate)); };

            if (!sources.packageDirectory.empty())
            {
                const std::filesystem::path candidate = sources.packageDirectory / file;
                std::error_code error;
                const std::filesystem::path library = std::filesystem::absolute(candidate, error);
                if (!error && std::filesystem::is_regular_file(library, error))
                {
                    return registry.Load(library, name, std::move(settings));
                }
                lookedAt(candidate);
            }
            if (!sources.projectDirectory.empty())
            {
                const std::filesystem::path candidate =
                    sources.projectDirectory / "plugins" / name / "bin" / PluginPlatformFolder() / file;
                std::error_code error;
                if (std::filesystem::is_regular_file(candidate, error))
                {
                    // Loaded by its real path, once that is known to be inside the plugin's folder
                    auto library = ProjectLibrary(sources.projectDirectory, name, candidate);
                    if (!library)
                    {
                        return std::unexpected(std::move(library.error()));
                    }
                    return registry.Load(*library, name, std::move(settings));
                }
                lookedAt(candidate);
            }
            return std::unexpected(looked.empty() ? std::string("there is nowhere to load it from")
                                                  : std::format("no library {}", looked));
        }
    }

    std::expected<std::vector<std::string>, std::string> ReadProjectPluginList(const IO::ProjectFile &project)
    {
        std::vector<std::string> names;
        const auto build = project.unknownKeys.find("build");
        if (build == project.unknownKeys.end() || build->is_null())
        {
            return names;
        }
        if (!build->is_object())
        {
            return std::unexpected(std::string("build: not an object"));
        }
        const auto plugins = build->find("plugins");
        if (plugins == build->end() || plugins->is_null())
        {
            return names;
        }
        if (!plugins->is_array())
        {
            return std::unexpected(std::string("build.plugins: not an array"));
        }
        if (plugins->size() > MaxProjectPlugins)
        {
            return std::unexpected(std::format("build.plugins: more than {} plugins", MaxProjectPlugins));
        }
        for (const nlohmann::json &entry : *plugins)
        {
            if (entry.is_string())
            {
                const std::string &text = entry.get_ref<const std::string &>();
                if (const std::string_view reserved = PluginRegistry::ReservedNameReason(text); !reserved.empty())
                {
                    return std::unexpected(std::format("build.plugins: '{}' can't be a plugin's name: {}", text, reserved));
                }
            }
            if (!entry.is_string() || !PluginRegistry::IsPluginName(entry.get_ref<const std::string &>()))
            {
                return std::unexpected(std::format(
                    "build.plugins: an entry is not a plugin name (letters, digits, '-' and '_', at most {})",
                    PluginRegistry::MaxNameLength));
            }
            const std::string &name = entry.get_ref<const std::string &>();
            if (std::ranges::any_of(names, [&name](const std::string &other) { return EqualIgnoringAsciiCase(other, name); }))
            {
                return std::unexpected(std::format("build.plugins: '{}' is listed twice", name));
            }
            names.push_back(name);
        }
        return names;
    }

    namespace
    {
        /// An object's member of that name, or null
        const nlohmann::json *Member(const nlohmann::json *object, const std::string_view name)
        {
            if (object == nullptr || !object->is_object())
            {
                return nullptr;
            }
            const auto found = object->find(name);
            return found != object->end() ? &*found : nullptr;
        }

        const nlohmann::json *BuildSettings(const IO::ProjectFile &project)
        {
            const auto build = project.unknownKeys.find("build");
            return build != project.unknownKeys.end() ? &*build : nullptr;
        }
    }

    namespace
    {
        /// This system's own target
        std::string_view SystemTarget()
        {
#if defined(N2ENGINE_PLATFORM_WEB)
            return "web";
#elif defined(N2ENGINE_PLATFORM_IOS)
            return "ios";
#elif defined(__ANDROID__)
            return "android";
#elif defined(_WIN32)
            return "windows";
#elif defined(__APPLE__)
            return "macos";
#else
            return "linux";
#endif
        }

        /**
         * What a project folder's plugin is for, when that is not this system: plugins/<name>/n2plugin.json's "platforms"
         * (n2build's rule: supportedPlugins, tools/n2build/lib/plugins.mjs). None for a plugin that is for this system or
         * says nothing, and for a manifest that can't be read, which a build reports.
         */
        std::optional<std::string> OtherPlatforms(const std::filesystem::path &projectDirectory, const std::string &name,
                                                  const std::string_view target)
        {
            std::ifstream file(projectDirectory / "plugins" / name / "n2plugin.json", std::ios::binary);
            const nlohmann::json manifest = file ? nlohmann::json::parse(file, nullptr, false) : nlohmann::json();
            const nlohmann::json *platforms = Member(&manifest, "platforms");
            if (platforms == nullptr || !platforms->is_array())
            {
                return std::nullopt;
            }
            std::string others;
            for (const nlohmann::json &platform : *platforms)
            {
                if (!platform.is_string())
                {
                    return std::nullopt;
                }
                const std::string &text = platform.get_ref<const std::string &>();
                if (text == target || text == SystemTarget())
                {
                    return std::nullopt;
                }
                others += (others.empty() ? "" : ", ") + text;
            }
            return std::format("the plugin is for {}, not for {}", others.empty() ? "no target" : others, target);
        }
    }

    std::string PluginSettingsTarget(const IO::ProjectFile &project)
    {
        const nlohmann::json *packaged = Member(BuildSettings(project), "packagedTarget");
        if (packaged != nullptr && packaged->is_string())
        {
            return packaged->get<std::string>();
        }
        return std::string(SystemTarget());
    }

    PluginSettings ReadPluginSettings(const IO::ProjectFile &project, const std::string_view plugin, const std::string_view target)
    {
        PluginSettings settings;
        const nlohmann::json *build = BuildSettings(project);
        const nlohmann::json *own = Member(Member(build, "targets"), target);
        // The target's last: they win
        for (const nlohmann::json *from : {Member(build, "pluginSettings"), Member(own, "pluginSettings")})
        {
            const nlohmann::json *values = Member(from, plugin);
            if (values == nullptr || !values->is_object())
            {
                continue;
            }
            for (const auto &[key, value] : values->items())
            {
                if (!value.is_string() || value.get_ref<const std::string &>().find('\0') != std::string::npos)
                {
                    Logger::Warn(std::format("The setting '{}' of the native plugin '{}' is not text and is left out", key, plugin));
                    continue;
                }
                settings.insert_or_assign(key, value.get<std::string>());
            }
        }
        return settings;
    }

    std::string_view PluginPlatformFolder()
    {
#if defined(N2ENGINE_PLATFORM_WEB) || defined(N2ENGINE_PLATFORM_IOS)
        return {};
#elif defined(_M_ARM64) || defined(__aarch64__)
#if defined(_WIN32)
        return "windows-arm64";
#elif defined(__ANDROID__)
        return "android-arm64";
#elif defined(__APPLE__)
        return "macos-arm64";
#elif defined(__linux__)
        return "linux-arm64";
#else
        return {};
#endif
#elif defined(_M_X64) || defined(__x86_64__)
#if defined(_WIN32)
        return "windows-x86_64";
#elif defined(__ANDROID__)
        return "android-x86_64";
#elif defined(__APPLE__)
        return "macos-x86_64";
#elif defined(__linux__)
        return "linux-x86_64";
#else
        return {};
#endif
#elif defined(__ANDROID__) && defined(__arm__)
        return "android-arm";
#elif defined(__ANDROID__) && defined(__i386__)
        return "android-x86";
#else
        return {};
#endif
    }

    std::string PluginLibraryFileName(const std::string_view name)
    {
#ifdef _WIN32
        return std::format("{}.dll", name);
#else
        return std::format("lib{}.so", name);
#endif
    }

    PluginLoadReport LoadProjectPlugins(const std::span<const std::string> names, const PluginSources &sources)
    {
        PluginLoadReport report;
        for (const std::string &name : names)
        {
            // A name becomes part of a path: checked here too, whoever made the list
            if (!PluginRegistry::IsPluginName(name))
            {
                const std::string_view reserved = PluginRegistry::ReservedNameReason(name);
                report.failed.push_back(
                    {name, reserved.empty() ? std::string("not a plugin name")
                                            : std::format("not a plugin name: {}", reserved)});
                continue;
            }
            if (!sources.projectDirectory.empty() && PluginRegistry::Instance().Find(name) == nullptr)
            {
                const std::string target =
                    sources.project != nullptr ? PluginSettingsTarget(*sources.project) : std::string(SystemTarget());
                if (auto others = OtherPlatforms(sources.projectDirectory, name, target))
                {
                    report.notForThisPlatform.push_back({name, std::move(*others)});
                    continue;
                }
            }
            if (auto loaded = LoadOne(name, sources))
            {
                report.loaded.push_back(name);
            }
            else
            {
                report.failed.push_back({name, std::move(loaded.error())});
            }
        }
        return report;
    }

    PluginLoadReport LoadGamePlugins(const IO::ProjectFile &project, const PluginSources &sources)
    {
        const auto names = ReadProjectPluginList(project);
        if (!names)
        {
            Logger::Error(std::format("No native plugin is loaded: {}", names.error()));
            return {};
        }
        PluginSources from = sources;
        from.project = &project;
        PluginLoadReport report = LoadProjectPlugins(*names, from);
        for (const PluginFailure &other : report.notForThisPlatform)
        {
            Logger::Info(std::format("The native plugin '{}' is left out: {}", other.name, other.reason));
        }
        for (const PluginFailure &failure : report.failed)
        {
            Logger::Error(std::format("The native plugin '{}' is not loaded: {}", failure.name, failure.reason));
        }
        return report;
    }
}

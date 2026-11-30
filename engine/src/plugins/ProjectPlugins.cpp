#include "engine/plugins/ProjectPlugins.hpp"

#include <algorithm>
#include <format>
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

        /// The loaded plugin or why there is none
        std::expected<const Plugin *, std::string> LoadOne(const std::string &name, const PluginSources &sources)
        {
            PluginRegistry &registry = PluginRegistry::Instance();
            if (const Plugin *plugin = registry.Find(name))
            {
                return plugin;
            }
            for (const LinkedPlugin &linked : sources.linked)
            {
                if (linked.name == name)
                {
                    return registry.Register(linked.init, name);
                }
            }
            if (!PluginRegistry::LoadsLibraries() || PluginPlatformFolder().empty())
            {
                return std::unexpected(std::string(
                    "this platform loads no plugin libraries, and the plugin is not linked into the program"));
            }

            const std::string file = PluginLibraryFileName(name);
            std::vector<std::filesystem::path> candidates;
            if (!sources.packageDirectory.empty())
            {
                candidates.push_back(sources.packageDirectory / file);
            }
            if (!sources.projectDirectory.empty())
            {
                candidates.push_back(sources.projectDirectory / "plugins" / name / "bin" / PluginPlatformFolder() / file);
            }

            std::string looked;
            for (const std::filesystem::path &candidate : candidates)
            {
                std::error_code error;
                const std::filesystem::path library = std::filesystem::absolute(candidate, error);
                if (!error && std::filesystem::is_regular_file(library, error))
                {
                    return registry.Load(library, name);
                }
                // PathToUtf8: a folder the code page can't spell (generic_string would throw on Windows) is still named
                looked += std::format("{}{}", looked.empty() ? "" : " or ", IO::PathToUtf8(candidate));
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
                report.failed.push_back({name, "not a plugin name"});
                continue;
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
        PluginLoadReport report = LoadProjectPlugins(*names, sources);
        for (const PluginFailure &failure : report.failed)
        {
            Logger::Error(std::format("The native plugin '{}' is not loaded: {}", failure.name, failure.reason));
        }
        return report;
    }
}

#include "engine/plugins/PluginRegistry.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <format>
#include <system_error>
#include <utility>

#include "engine/Logger.hpp"

#if defined(N2ENGINE_PLATFORM_WEB) || defined(N2ENGINE_PLATFORM_IOS)
#define N2_PLUGIN_LIBRARIES 0
#else
#define N2_PLUGIN_LIBRARIES 1
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace N2Engine::Plugins
{
    /// One plugin and the host table it was given. Heap-allocated and kept for the life of the process: the plugin may
    /// keep the table's address, and Lua keeps the functions'.
    struct PluginRegistry::Record
    {
        n2_host host{};
        Plugin plugin;
        /// True while the entry function runs: the only time functions may be registered
        bool starting = false;
        /// The first registration the host refused (empty: none)
        std::string refusal;
    };

    namespace
    {
        /// What a log line calls a plugin that has not said its name yet
        std::string LabelOf(const Plugin &plugin)
        {
            if (!plugin.name.empty())
            {
                return plugin.name;
            }
            return plugin.path.empty() ? std::string("(starting)") : plugin.path.filename().string();
        }

        bool IsNameCharacter(const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        }

        /// `text` up to its terminating zero or one character past the longest name, whichever comes first
        std::string_view BoundedName(const char *text)
        {
            std::size_t length = 0;
            while (length <= PluginRegistry::MaxNameLength && text[length] != '\0')
            {
                ++length;
            }
            return {text, length};
        }

        bool IsFunctionName(const std::string_view name)
        {
            return !name.empty() && name.size() <= PluginRegistry::MaxNameLength && std::ranges::all_of(name, IsNameCharacter) &&
                   !(name.front() >= '0' && name.front() <= '9');
        }
    }

    PluginRegistry::PluginRegistry() = default;
    PluginRegistry::~PluginRegistry() = default;

    PluginRegistry &PluginRegistry::Instance()
    {
        // Leaked on purpose: a plugin and the Lua state may reach it while the process's statics are destroyed
        static auto *instance = new PluginRegistry();
        return *instance;
    }

    bool PluginRegistry::LoadsLibraries()
    {
        return N2_PLUGIN_LIBRARIES != 0;
    }

    bool PluginRegistry::IsPluginName(const std::string_view name)
    {
        return !name.empty() && name.size() <= MaxNameLength &&
               std::ranges::all_of(name, [](const char c) { return IsNameCharacter(c) || c == '-'; });
    }

    const Plugin *PluginRegistry::Find(const std::string_view name) const
    {
        for (const auto &record : _records)
        {
            if (record->plugin.name == name)
            {
                return &record->plugin;
            }
        }
        return nullptr;
    }

    std::vector<const Plugin *> PluginRegistry::Loaded() const
    {
        std::vector<const Plugin *> plugins;
        plugins.reserve(_records.size());
        for (const auto &record : _records)
        {
            plugins.push_back(&record->plugin);
        }
        return plugins;
    }

    bool PluginRegistry::ForgetForTesting(const std::string_view name)
    {
        const auto found = std::ranges::find_if(_records, [name](const auto &record) { return record->plugin.name == name; });
        if (found == _records.end())
        {
            return false;
        }
        _refused.push_back(std::move(*found));
        _records.erase(found);
        return true;
    }

    std::expected<const Plugin *, std::string> PluginRegistry::Register(const n2_plugin_init_function init,
                                                                        const std::string_view expectedName)
    {
        if (init == nullptr)
        {
            return std::unexpected(std::string("Native plugin: no entry function"));
        }
        return Start(init, {}, expectedName);
    }

    std::expected<const Plugin *, std::string> PluginRegistry::Load(const std::filesystem::path &library,
                                                                    const std::string_view expectedName)
    {
        const std::string shown = library.string();
#if N2_PLUGIN_LIBRARIES
        if (!library.is_absolute())
        {
            return std::unexpected(std::format("Native plugin {}: the path must be absolute", shown));
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(library, error))
        {
            return std::unexpected(std::format("Native plugin {}: no such file", shown));
        }
#ifdef _WIN32
        // The plugin's own folder and the system's default folders for what it depends on; never the working directory.
        // These search flags need backslashes.
        std::filesystem::path native = library;
        native.make_preferred();
        const HMODULE handle = LoadLibraryExW(native.c_str(), nullptr,
                                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (handle == nullptr)
        {
            const DWORD code = GetLastError();
            return std::unexpected(std::format("Native plugin {}: the library can't be loaded: {} ({})", shown,
                                               std::system_category().message(static_cast<int>(code)), code));
        }
        const auto init = reinterpret_cast<n2_plugin_init_function>(
            reinterpret_cast<void *>(GetProcAddress(handle, "n2_plugin_init")));
        const auto close = [handle] { FreeLibrary(handle); };
#else
        void *handle = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr)
        {
            const char *reason = dlerror();
            return std::unexpected(std::format("Native plugin {}: the library can't be loaded: {}", shown,
                                               reason != nullptr ? reason : "unknown error"));
        }
        const auto init = reinterpret_cast<n2_plugin_init_function>(dlsym(handle, "n2_plugin_init"));
        const auto close = [handle] { dlclose(handle); };
#endif
        if (init == nullptr)
        {
            close();
            return std::unexpected(std::format(
                "Native plugin {}: the library does not export n2_plugin_init (write its entry with N2_PLUGIN_ENTRY, "
                "without N2_PLUGIN_STATIC)", shown));
        }
        auto started = Start(init, library, expectedName);
        if (!started)
        {
            close();
        }
        return started;
#else
        return std::unexpected(std::format(
            "Native plugin {}: this platform does not load plugin libraries (a plugin is linked into the program)", shown));
#endif
    }

    std::expected<const Plugin *, std::string> PluginRegistry::Start(const n2_plugin_init_function init,
                                                                     const std::filesystem::path &path,
                                                                     const std::string_view expectedName)
    {
        auto record = std::make_unique<Record>();
        // The host table's address is the plugin's to keep, and loading a loaded library again runs its entry again and
        // may replace what it kept: the record of an entry that does not end in a loaded plugin is kept too
        struct KeepRefused
        {
            std::unique_ptr<Record> &record;
            std::vector<std::unique_ptr<Record>> &refused;
            ~KeepRefused()
            {
                if (record)
                {
                    record->starting = false;
                    refused.push_back(std::move(record));
                }
            }
        } keep{record, _refused};
        record->plugin.path = path;
        record->starting = true;
        record->host.struct_size = static_cast<std::uint32_t>(sizeof(n2_host));
        record->host.abi = N2_PLUGIN_ABI;
        record->host.context = record.get();
        record->host.log = [](void *context, const std::int32_t level, const char *text)
        {
            if (context == nullptr || text == nullptr)
            {
                return;
            }
            const std::string line = std::format("Plugin {}: {}", LabelOf(static_cast<Record *>(context)->plugin), text);
            if (level == N2_LOG_ERROR)
            {
                Logger::Error(line);
            }
            else if (level == N2_LOG_WARN)
            {
                Logger::Warn(line);
            }
            else
            {
                Logger::Info(line);
            }
        };
        record->host.register_function = [](void *context, const char *name, const n2_function function, void *user) -> int
        {
            if (context == nullptr)
            {
                return 1;
            }
            auto &target = *static_cast<Record *>(context);
            const auto refuse = [&target](std::string why)
            {
                if (target.refusal.empty())
                {
                    target.refusal = std::move(why);
                }
                return 1;
            };
            if (!target.starting)
            {
                Logger::Error(std::format("Plugin {}: functions can only be registered while the plugin starts",
                                          LabelOf(target.plugin)));
                return 1;
            }
            if (name == nullptr || !IsFunctionName(BoundedName(name)))
            {
                return refuse("a function name is not letters, digits and '_' (not first a digit), at most 64");
            }
            if (function == nullptr)
            {
                return refuse(std::format("the function '{}' is null", name));
            }
            if (std::ranges::any_of(target.plugin.functions, [name](const PluginFunction &f) { return f.name == name; }))
            {
                return refuse(std::format("the function '{}' is registered twice", name));
            }
            if (target.plugin.functions.size() >= MaxFunctions)
            {
                return refuse(std::format("more than {} functions", MaxFunctions));
            }
            target.plugin.functions.push_back({name, function, user});
            return 0;
        };
        record->host.register_state = [](void *context, const n2_state_hooks *hooks) -> int
        {
            if (context == nullptr)
            {
                return 1;
            }
            auto &target = *static_cast<Record *>(context);
            const auto refuse = [&target](std::string why)
            {
                if (target.refusal.empty())
                {
                    target.refusal = std::move(why);
                }
                return 1;
            };
            if (!target.starting)
            {
                Logger::Error(std::format("Plugin {}: state callbacks can only be registered while the plugin starts",
                                          LabelOf(target.plugin)));
                return 1;
            }
            // Nothing past struct_size is read, and it must reach the last callback
            if (hooks == nullptr || hooks->struct_size < offsetof(n2_state_hooks, hash) + sizeof(hooks->hash))
            {
                return refuse("the state callbacks are null or their struct_size is too small");
            }
            if (hooks->save == nullptr || hooks->load == nullptr || hooks->hash == nullptr)
            {
                return refuse("the state callbacks need all of save, load and hash");
            }
            if (target.plugin.state.has_value())
            {
                return refuse("the state callbacks are registered twice");
            }
            n2_state_hooks copy{};
            copy.struct_size = static_cast<std::uint32_t>(sizeof(n2_state_hooks));
            copy.user = hooks->user;
            copy.save = hooks->save;
            copy.load = hooks->load;
            copy.hash = hooks->hash;
            target.plugin.state = copy;
            return 0;
        };

        const std::string label = path.empty() ? std::string("(linked in)") : path.string();
        n2_plugin_info info{};
        info.struct_size = static_cast<std::uint32_t>(sizeof(n2_plugin_info));
        std::array<char, N2_PLUGIN_ERROR_CAPACITY> message{};
        int code = 0;
        try
        {
            code = init(&record->host, &info, message.data(), static_cast<std::uint32_t>(message.size()));
        }
        catch (const std::exception &e)
        {
            // Against the interface's rules, and not safe across every compiler; reported where it can be
            return std::unexpected(std::format("Native plugin {}: its entry function threw: {}", label, e.what()));
        }
        catch (...)
        {
            return std::unexpected(std::format("Native plugin {}: its entry function threw", label));
        }
        record->starting = false;
        message.back() = '\0';

        // The ABI first: a plugin built for a newer one may well have failed because of it
        if (info.abi > N2_PLUGIN_ABI)
        {
            return std::unexpected(std::format(
                "Native plugin {}: it was built for plugin ABI {} and this engine supports up to {}", label, info.abi,
                N2_PLUGIN_ABI));
        }
        if (code != 0)
        {
            return std::unexpected(std::format("Native plugin {}: it refused to start: {}", label,
                                               message.front() != '\0' ? message.data() : "no reason given"));
        }
        if (info.abi == 0)
        {
            return std::unexpected(std::format(
                "Native plugin {}: its entry function did not set the ABI it was built for (info->abi = N2_PLUGIN_ABI)",
                label));
        }
        if (info.name == nullptr || !IsPluginName(BoundedName(info.name)))
        {
            return std::unexpected(std::format(
                "Native plugin {}: its name must be letters, digits, '-' and '_', at most 64 characters", label));
        }
        if (!expectedName.empty() && expectedName != info.name)
        {
            return std::unexpected(std::format("Native plugin {}: it calls itself '{}' and '{}' was asked for", label,
                                               info.name, expectedName));
        }
        if (!record->refusal.empty())
        {
            return std::unexpected(std::format("Native plugin {} ({}): {}", info.name, label, record->refusal));
        }
        if (Find(info.name) != nullptr)
        {
            return std::unexpected(std::format("Native plugin {}: a plugin named '{}' is already loaded", label, info.name));
        }
        if (record->plugin.state.has_value())
        {
            // The version goes into every rollback snapshot: read no further than its bound
            std::size_t length = 0;
            while (info.version != nullptr && length <= MaxStateVersionLength && info.version[length] != '\0')
            {
                ++length;
            }
            if (length > MaxStateVersionLength)
            {
                return std::unexpected(std::format(
                    "Native plugin {} ({}): a plugin with state callbacks needs a version of at most {} bytes", info.name,
                    label, MaxStateVersionLength));
            }
            const auto stateful =
                std::ranges::count_if(_records, [](const auto &other) { return other->plugin.state.has_value(); });
            if (static_cast<std::size_t>(stateful) >= MaxStatePlugins)
            {
                return std::unexpected(std::format("Native plugin {} ({}): {} plugins with state callbacks are loaded, the "
                                                   "most there may be",
                                                   info.name, label, MaxStatePlugins));
            }
        }
        record->plugin.name = info.name;
        record->plugin.version = info.version != nullptr ? info.version : "";
        _records.push_back(std::move(record));
        const Plugin &plugin = _records.back()->plugin;
        Logger::Info(std::format("Native plugin {} {} loaded ({} functions)", plugin.name, plugin.version,
                                 plugin.functions.size()));
        return &plugin;
    }
}

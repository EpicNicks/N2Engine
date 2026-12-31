#include "engine/plugins/PluginRegistry.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <exception>
#include <format>
#include <system_error>
#include <utility>

#include <profiler/Profiler.hpp>

#include "engine/Logger.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginEvents.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

#if defined(N2ENGINE_PLATFORM_WEB) || defined(N2ENGINE_PLATFORM_IOS) || defined(N2ENGINE_NO_PLUGIN_LIBRARIES)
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
        /// What the game set for it: complete before the entry function runs and unchanged after, as the plugin keeps
        /// addresses in it
        PluginSettings settings;
        /// What a log line calls the plugin. Any thread reads it, so what it points at never changes: startingLabel, and
        /// plugin.name once the plugin has loaded
        std::string startingLabel;
        std::atomic<const std::string *> label{&startingLabel};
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
            return plugin.path.empty() ? std::string("(starting)") : IO::PathToUtf8(plugin.path.filename());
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

    namespace
    {
        // Libraries a plugin's file must not be named after (lower-case, as the plugin name: "<name>.dll" on Windows,
        // "lib<name>.so" elsewhere): beside a packaged game's executable it would be found before the real one. Windows
        // system and runtime libraries, the graphics and input ones a game loads, the C runtime's on Linux (both the
        // plugin name that gives its file name and the file's own stem), and what a player is packaged with.
        constexpr auto ReservedLibraries = std::to_array<std::string_view>({
            // Windows
            "advapi32", "bcrypt", "cfgmgr32", "comctl32", "comdlg32", "crypt32", "d3d9", "d3d11", "d3d12",
            "d3dcompiler_47", "dbgcore", "dbghelp", "dinput8", "dsound", "dwmapi", "dxcompiler", "dxgi", "dxil", "gdi32",
            "glu32", "hid", "imm32", "iphlpapi", "kernel32", "kernelbase", "msvcp140", "msvcp140_1", "msvcp140_2",
            "msvcrt", "ntdll", "ole32", "oleaut32", "opengl32", "secur32", "setupapi", "shell32", "shlwapi", "ucrtbase",
            "user32", "userenv", "uxtheme", "vcruntime140", "vcruntime140_1", "version", "vulkan-1", "winhttp", "wininet",
            "winmm", "ws2_32", "xinput1_3", "xinput1_4", "xinput9_1_0",
            // Linux and Android
            "c", "dl", "egl", "gcc_s", "gl", "libc", "libdl", "libm", "libpthread", "m", "pthread", "rt", "vulkan",
            "x11",
            // What a player is packaged with (OpenAL, PhysX)
            "openal", "openal32", "physx_64", "physxcommon_64", "physxcooking_64", "physxdevice64", "physxfoundation_64",
            "physxgpu_64", "soft_oal",
        });

        char LowerAscii(const char c)
        {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }

        bool IsDeviceName(const std::string_view lower)
        {
            if (lower == "con" || lower == "prn" || lower == "aux" || lower == "nul")
            {
                return true;
            }
            return lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt")) && lower[3] >= '0' &&
                   lower[3] <= '9';
        }
    }

    bool PluginRegistry::IsFunctionName(const std::string_view name)
    {
        return !name.empty() && name.size() <= MaxNameLength && std::ranges::all_of(name, IsNameCharacter) &&
               !(name.front() >= '0' && name.front() <= '9');
    }

    bool PluginRegistry::IsPluginName(const std::string_view name)
    {
        return !name.empty() && name.size() <= MaxNameLength &&
               std::ranges::all_of(name, [](const char c) { return IsNameCharacter(c) || c == '-'; }) &&
               ReservedNameReason(name).empty();
    }

    std::string_view PluginRegistry::ReservedNameReason(const std::string_view name)
    {
        std::string lower(name);
        std::ranges::transform(lower, lower.begin(), LowerAscii);
        if (IsDeviceName(lower))
        {
            return "it is a Windows device name (CON, PRN, AUX, NUL, COM0-COM9, LPT0-LPT9), which no file can be called";
        }
        if (std::ranges::find(ReservedLibraries, std::string_view(lower)) != ReservedLibraries.end())
        {
            return "it is the name of a system or engine library, which the plugin's library would shadow beside a "
                   "packaged game";
        }
        return {};
    }

    std::span<const std::string_view> PluginRegistry::ReservedLibraryNames()
    {
        return ReservedLibraries;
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

    bool PluginRegistry::HasComponentState() const
    {
        return std::ranges::any_of(_records, [](const auto &record) { return record->plugin.HasComponentState(); });
    }

    bool PluginRegistry::ForgetForTesting(const std::string_view name)
    {
        const auto found = std::ranges::find_if(_records, [name](const auto &record) { return record->plugin.name == name; });
        if (found == _records.end())
        {
            return false;
        }
        for (const PluginComponentType &type : (*found)->plugin.components)
        {
            ComponentRegistry::Instance().Unregister(type.typeName);
        }
        _refused.push_back(std::move(*found));
        _records.erase(found);
        return true;
    }

    std::expected<const Plugin *, std::string> PluginRegistry::Register(const n2_plugin_init_function init,
                                                                        const std::string_view expectedName,
                                                                        PluginSettings settings)
    {
        if (init == nullptr)
        {
            return std::unexpected(std::string("Native plugin: no entry function"));
        }
        return Start(init, {}, expectedName, std::move(settings));
    }

    std::expected<const Plugin *, std::string> PluginRegistry::Load(const std::filesystem::path &library,
                                                                    const std::string_view expectedName,
                                                                    PluginSettings settings)
    {
        // Never throws, unlike string() for a folder the Windows code page can't spell
        const std::string shown = IO::PathToUtf8(library);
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
        auto started = Start(init, library, expectedName, std::move(settings));
        if (!started)
        {
            close();
        }
        return started;
#else
        (void)settings;
        return std::unexpected(std::format(
            "Native plugin {}: this platform does not load plugin libraries (a plugin is linked into the program)", shown));
#endif
    }

    /// A registration of the host table: reads a description and adds it to the starting plugin's list `to`. 0, or 1 when
    /// it is refused.
    template <typename List, typename Read, typename NameOf>
    int PluginRegistry::AddDescription(void *context, const std::string_view what, const std::size_t most, List Plugin::*to,
                                       const Read &read, const NameOf &nameOf)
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
            Logger::Error(std::format("Plugin {}: {} can only be registered while the plugin starts", LabelOf(target.plugin),
                                      what));
            return 1;
        }
        // Nothing may be thrown into the plugin
        try
        {
            auto described = read();
            if (!described)
            {
                return refuse(std::move(described.error()));
            }
            List &list = target.plugin.*to;
            if (std::ranges::any_of(list, [&](const auto &other) { return nameOf(other) == nameOf(*described); }))
            {
                return refuse(std::format("two {} are called '{}'", what, nameOf(*described)));
            }
            if (list.size() >= most)
            {
                return refuse(std::format("more than {} {}", most, what));
            }
            list.push_back(std::move(*described));
            return 0;
        }
        catch (...)
        {
            return refuse("a description could not be copied (out of memory?)");
        }
    }

    namespace
    {
        /// The scopes that plugins have open on a thread (n2_host.profile_begin)
        struct PluginScopes
        {
            std::array<Profiling::OpenScope, 64> open{};
            std::size_t depth = 0;
        };
        constinit thread_local PluginScopes pluginScopes;
    }

    std::expected<const Plugin *, std::string> PluginRegistry::Start(const n2_plugin_init_function init,
                                                                     const std::filesystem::path &path,
                                                                     const std::string_view expectedName,
                                                                     PluginSettings settings)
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
        record->settings = std::move(settings);
        record->startingLabel = expectedName.empty() ? LabelOf(record->plugin) : std::string(expectedName);
        record->starting = true;
        record->host.struct_size = static_cast<std::uint32_t>(sizeof(n2_host));
        record->host.abi = N2_PLUGIN_ABI;
        record->host.context = record.get();
        // What this engine offers beyond the first ABI 1 tables (n2plugin.h): the world table (P7a), the events (P7b),
        // other components' fields (P7c), component instance state (#546), and the engine's components, new objects,
        // physics, input and entities (#563), and the game's settings, events and the platform (#627)
        record->host.engine_features =
            N2_FEATURE_WORLD | N2_FEATURE_EVENTS | N2_FEATURE_FIELDS | N2_FEATURE_COMPONENT_STATE |
            N2_FEATURE_ENGINE_COMPONENTS | N2_FEATURE_SPAWN | N2_FEATURE_PHYSICS | N2_FEATURE_INPUT |
            N2_FEATURE_ENTITIES | N2_FEATURE_SETTINGS | N2_FEATURE_POST_EVENT | N2_FEATURE_PLATFORM |
            (Profiling::kRecorderBuilt ? N2_FEATURE_PROFILER : 0u);
        // Any thread
        record->host.log = [](void *context, const std::int32_t level, const char *text)
        {
            if (context == nullptr || text == nullptr)
            {
                return;
            }
            const std::string line = std::format(
                "Plugin {}: {}", *static_cast<const Record *>(context)->label.load(std::memory_order_acquire), text);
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
        record->host.register_component = [](void *context, const n2_component *component) -> int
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
                Logger::Error(std::format("Plugin {}: components can only be registered while the plugin starts",
                                          LabelOf(target.plugin)));
                return 1;
            }
            // Nothing may be thrown into the plugin
            try
            {
                auto type = ReadPluginComponentType(component);
                if (!type)
                {
                    return refuse(std::move(type.error()));
                }
                std::vector<PluginComponentType> &components = target.plugin.components;
                if (std::ranges::any_of(components, [&type](const PluginComponentType &other)
                    { return other.name == type->name; }))
                {
                    return refuse(std::format("the component '{}' is registered twice", type->name));
                }
                if (components.size() >= N2_PLUGIN_MAX_COMPONENTS)
                {
                    return refuse(std::format("more than {} components", N2_PLUGIN_MAX_COMPONENTS));
                }
                components.push_back(std::move(*type));
                return 0;
            }
            catch (...)
            {
                return refuse("a component could not be copied (out of memory?)");
            }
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
        record->host.register_entity_component = [](void *context, const n2_entity_component *component) -> int
        {
            return AddDescription(context, "entity components", N2_PLUGIN_MAX_ENTITY_TYPES, &Plugin::entityTypes,
                                  [component] { return ReadPluginEntityType(component); },
                                  [](const PluginEntityType &type) -> const std::string & { return type.desc.name; });
        };
        record->host.register_system = [](void *context, const n2_system *system) -> int
        {
            return AddDescription(context, "systems", N2_PLUGIN_MAX_SYSTEMS, &Plugin::systems,
                                  [system] { return ReadPluginSystem(system); },
                                  [](const PluginSystem &added) -> const std::string & { return added.name; });
        };
        record->host.find_entity_type = [](void *context, const char *name) -> n2_entity_type
        {
            if (context == nullptr || name == nullptr)
            {
                return N2_NO_ENTITY_TYPE;
            }
            try
            {
                return FindEntityType(static_cast<Record *>(context)->plugin.name, name).index;
            }
            catch (...)
            {
                return N2_NO_ENTITY_TYPE;
            }
        };
        record->host.get_setting = [](void *context, const char *key) -> const char *
        {
            if (context == nullptr || key == nullptr)
            {
                return nullptr;
            }
            const PluginSettings &values = static_cast<const Record *>(context)->settings;
            const auto found = values.find(std::string_view(key));
            return found != values.end() ? found->second.c_str() : nullptr;
        };
        // Any thread
        record->host.post_event = [](void *context, const char *name, const void *data, const std::uint32_t size) -> int
        {
            if (context == nullptr)
            {
                return 1;
            }
            const auto &source = *static_cast<const Record *>(context);
            return PluginEvents::Post(&source.plugin, *source.label.load(std::memory_order_acquire), name, data, size) ? 0 : 1;
        };
        record->host.get_platform = [](void *, n2_platform *platform) -> int
        {
            const std::optional<n2_platform> &known = Instance()._platform;
            // All of the first version's; a later one's fields only as far as the plugin's struct goes
            constexpr std::size_t First = offsetof(n2_platform, view_controller) + sizeof(platform->view_controller);
            if (platform == nullptr || platform->struct_size < First || !known)
            {
                return 1;
            }
            n2_platform answer = *known;
            answer.struct_size = platform->struct_size;
            std::memcpy(platform, &answer, std::min<std::size_t>(platform->struct_size, sizeof(answer)));
            return 0;
        };
        record->host.profile_name = [](void *context, const char *name) -> std::uint32_t
        {
            if (context == nullptr || name == nullptr)
            {
                return 0;
            }
            try
            {
                return Profiling::RegisterName(
                    Profiling::Category::Plugin,
                    std::format("{}: {}", *static_cast<const Record *>(context)->label.load(std::memory_order_acquire), name));
            }
            catch (...) // out of memory: nothing may leave through the plugin
            {
                return 0;
            }
        };
        record->host.profile_begin = [](void *, const std::uint32_t name)
        {
            PluginScopes &scopes = pluginScopes;
            if (scopes.depth < scopes.open.size())
            {
                scopes.open[scopes.depth] = name != 0 && Profiling::IsRecording() ? Profiling::BeginScope(name) : Profiling::OpenScope{};
            }
            ++scopes.depth;
        };
        record->host.profile_end = [](void *)
        {
            PluginScopes &scopes = pluginScopes;
            if (scopes.depth == 0)
            {
                return;
            }
            if (--scopes.depth < scopes.open.size() && scopes.open[scopes.depth].session != 0)
            {
                Profiling::EndScope(scopes.open[scopes.depth]);
            }
        };
        record->host.profile_counter = [](void *, const std::uint32_t name, const double value)
        {
            if (name != 0 && Profiling::IsRecording())
            {
                Profiling::Counter(name, value);
            }
        };

        const std::string label = path.empty() ? std::string("(linked in)") : IO::PathToUtf8(path);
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
            // One that passes on what the host answered says nothing itself: the host's own reason is the one to show
            const std::string_view unsaid = record->refusal.empty() ? "no reason given" : std::string_view(record->refusal);
            return std::unexpected(std::format("Native plugin {}: it refused to start: {}", label,
                                               message.front() != '\0' ? std::string_view(message.data()) : unsaid));
        }
        if (info.abi == 0)
        {
            return std::unexpected(std::format(
                "Native plugin {}: its entry function did not set the ABI it was built for (info->abi = N2_PLUGIN_ABI)",
                label));
        }
        if (info.name == nullptr || !IsPluginName(BoundedName(info.name)))
        {
            const std::string_view reserved =
                info.name == nullptr ? std::string_view() : ReservedNameReason(BoundedName(info.name));
            if (!reserved.empty())
            {
                return std::unexpected(
                    std::format("Native plugin {}: it calls itself '{}', which is refused: {}", label, info.name, reserved));
            }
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
        // Bounded and plain: the version is logged, hashed into the join fingerprint and written into rollback snapshots
        const std::string_view version = info.version != nullptr ? BoundedName(info.version) : std::string_view();
        if (version.size() > PluginRegistry::MaxVersionLength ||
            !std::ranges::all_of(version, [](const char c) { return c >= ' ' && c <= '~'; }))
        {
            return std::unexpected(std::format(
                "Native plugin {}: its version must be printable ASCII of at most 64 characters", label));
        }
        record->plugin.version = version;
        for (PluginComponentType &type : record->plugin.components)
        {
            NamePluginComponentType(type, record->plugin.name);
        }
        if (const auto refused = RegisterPluginEntityTypes(record->plugin))
        {
            return std::unexpected(std::format("Native plugin {} ({}): {}", info.name, label, *refused));
        }
        record->label.store(&record->plugin.name, std::memory_order_release);
        _records.push_back(std::move(record));
        const Plugin &plugin = _records.back()->plugin;
        RegisterPluginComponents(plugin);
        Logger::Info(std::format("Native plugin {} {} loaded ({} functions)", plugin.name, plugin.version,
                                 plugin.functions.size()));
        for (const PluginComponentType &type : plugin.components)
        {
            Logger::Info(std::format("Native plugin {}: component {}", plugin.name, type.typeName));
        }
        for (const PluginEntityType &type : plugin.entityTypes)
        {
            Logger::Info(std::format("Native plugin {}: entity component {}", plugin.name, type.desc.name));
        }
        for (const PluginSystem &system : plugin.systems)
        {
            Logger::Info(std::format("Native plugin {}: entity system {}.{}", plugin.name, plugin.name, system.name));
        }
        return &plugin;
    }
}

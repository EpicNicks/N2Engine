#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

#include "engine/plugins/PluginComponentType.hpp"
#include "engine/plugins/PluginEntities.hpp"

namespace N2Engine::Plugins
{
    /// A function a plugin registered. Its address is stable for the life of the process: Lua holds it.
    struct PluginFunction
    {
        std::string name;
        n2_function function = nullptr;
        void *user = nullptr;
    };

    /// What the game set for a plugin, by key (n2_host.get_setting)
    using PluginSettings = std::map<std::string, std::string, std::less<>>;

    /// A loaded plugin
    struct Plugin
    {
        std::string name;
        std::string version;
        /// The library it came from (empty for one registered with Register)
        std::filesystem::path path;
        /// In the order they were registered; unchanged once the plugin is loaded
        std::vector<PluginFunction> functions;
        /// The component types it registered, in that order; unchanged once the plugin is loaded (its components point
        /// at them). Each is in the ComponentRegistry under its typeName.
        std::vector<PluginComponentType> components;
        /// The entity component types and systems it registered, in that order (docs/entities.html#plugins)
        std::vector<PluginEntityType> entityTypes;
        std::vector<PluginSystem> systems;
        /// The simulation state callbacks it registered (all three set), for rollback netcode (PluginState.hpp)
        std::optional<n2_state_hooks> state;

        /// Whether one of its component types has instance state callbacks (PluginComponentType::HasInstanceState)
        [[nodiscard]] bool HasComponentState() const noexcept
        {
            for (const PluginComponentType &component : components)
            {
                if (component.HasInstanceState())
                {
                    return true;
                }
            }
            return false;
        }

        /// Whether a session's peers must run it alike, so a Join and a Spectate list it: it has state callbacks, or a
        /// component type with instance state callbacks (Plugins::HandshakePlugins)
        [[nodiscard]] bool IsStateful() const noexcept { return state.has_value() || HasComponentState(); }
    };

    /**
     * The native plugins of this process (issue #480; docs/scripting-lua.html#native-plugins; the interface they are
     * written against is plugins/include/n2plugin.h). A plugin is arbitrary native code: the engine loads none by
     * itself (a player does, for the ones its project lists: LoadGamePlugins), and a caller must only pass a library it
     * trusts. A plugin is never unloaded. Main thread only; a plugin's own threads reach the log and PluginEvents::Post.
     */
    class PluginRegistry
    {
    public:
        /// The most functions one plugin may register
        static constexpr std::size_t MaxFunctions = 1024;
        /// The longest plugin or function name
        static constexpr std::size_t MaxNameLength = 64;
        /// The most loaded plugins that may have simulation state callbacks
        static constexpr std::size_t MaxStatePlugins = 64;
        /// The longest version of a plugin (it is logged, hashed into the join fingerprint and travels in a rollback
        /// snapshot)
        static constexpr std::size_t MaxVersionLength = 64;

        static PluginRegistry &Instance();

        /// Whether this platform loads plugin libraries (not the web or iOS, which link plugins in)
        [[nodiscard]] static bool LoadsLibraries();

        /// Whether text is a plugin name: letters, digits, '-' and '_', at most MaxNameLength, not empty, and not a
        /// reserved name (ReservedNameReason)
        [[nodiscard]] static bool IsPluginName(std::string_view name);

        /// Whether text can be a function's or an event's name: letters, digits and '_', not first a digit, at most
        /// MaxNameLength, not empty
        [[nodiscard]] static bool IsFunctionName(std::string_view name);

        /**
         * Why a name made of a plugin name's characters is still refused, compared without ASCII case; empty when it is
         * not. A Windows device name (CON, PRN, AUX, NUL, COM0 to COM9, LPT0 to LPT9) is no file name on Windows, and
         * the name of a system or engine library (kernel32, d3d11, vulkan-1, libc, PhysX_64, OpenAL32, ...) would make a
         * plugin's library shadow it beside a packaged game's executable. The whole list is ReservedLibraryNames.
         */
        [[nodiscard]] static std::string_view ReservedNameReason(std::string_view name);

        /// The library names ReservedNameReason refuses, lower-case
        [[nodiscard]] static std::span<const std::string_view> ReservedLibraryNames();

        /**
         * Loads a shared library and runs its entry function n2_plugin_init. `library` must be an absolute path of a
         * file: the system's library search path is never used for it. An error says what was wrong (a missing file or
         * entry function, another ABI, a name taken, the plugin's own refusal) and leaves nothing loaded. With an
         * expectedName, a plugin that calls itself anything else is refused too. It reads `settings` from its entry function on.
         */
        std::expected<const Plugin *, std::string> Load(const std::filesystem::path &library,
                                                        std::string_view expectedName = {}, PluginSettings settings = {});

        /// As Load for an entry function that is already in the program (a statically linked plugin)
        std::expected<const Plugin *, std::string> Register(n2_plugin_init_function init,
                                                            std::string_view expectedName = {},
                                                            PluginSettings settings = {});

        /// The plugin of that name, or null
        [[nodiscard]] const Plugin *Find(std::string_view name) const;

        /// Every loaded plugin, in the order they were loaded
        [[nodiscard]] std::vector<const Plugin *> Loaded() const;

        /// Whether a loaded plugin has a component type with instance state callbacks (Plugin::HasComponentState).
        /// Allocates nothing: a rollback save asks it every tick.
        [[nodiscard]] bool HasComponentState() const;

        /**
         * Takes a plugin out of Find and Loaded, and its component types out of the ComponentRegistry; false when there is
         * none of that name. Nothing is freed or unloaded, so pointers to it and to its functions stay usable. TESTS ONLY: a test that must leave the process's list as it
         * found it. A plugin is never unloaded in a running game or editor, and nothing outside the tests calls this.
         */
        bool ForgetForTesting(std::string_view name);

        /// What n2_host.get_platform answers from now on; nothing (every platform but Android and iOS): not available. The
        /// player that has the objects sets it before it loads plugins, and takes it back before they go.
        void SetPlatform(const std::optional<n2_platform> &platform) { _platform = platform; }

        PluginRegistry(const PluginRegistry &) = delete;
        PluginRegistry &operator=(const PluginRegistry &) = delete;

    private:
        struct Record;

        PluginRegistry();
        ~PluginRegistry();

        template <typename List, typename Read, typename NameOf>
        static int AddDescription(void *context, std::string_view what, std::size_t most, List Plugin::*to, const Read &read,
                                  const NameOf &nameOf);

        std::expected<const Plugin *, std::string> Start(n2_plugin_init_function init, const std::filesystem::path &path,
                                                         std::string_view expectedName, PluginSettings settings);

        std::optional<n2_platform> _platform;
        std::vector<std::unique_ptr<Record>> _records;
        /// The host tables of entries that were refused (and of plugins ForgetForTesting took out): a plugin may still hold one
        std::vector<std::unique_ptr<Record>> _refused;
    };
}

#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include <n2plugin.h>

#include "engine/plugins/PluginRegistry.hpp"

/**
 * The simulation state of native plugins (issue #480; docs/netcode.html#plugin-state): the engine's side of the save,
 * load and hash callbacks a plugin registers with n2_host.register_state. Rollback snapshots and the state hash use
 * these. Main thread only, as every call into a plugin.
 */
namespace N2Engine::Plugins
{
    /// The most bytes one plugin's save may write
    inline constexpr std::size_t MaxStateBytes = N2_PLUGIN_MAX_STATE_BYTES;
    /// The most bytes one component instance's save may write (docs/netcode.html#component-state)
    inline constexpr std::size_t MaxInstanceStateBytes = N2_PLUGIN_MAX_INSTANCE_STATE_BYTES;
    /// The most bytes the saves of all plugins and all component instances in one snapshot may hold together
    inline constexpr std::size_t MaxTotalStateBytes = 2 * MaxStateBytes;
    /// Component instance state in one snapshot past which a rollback session warns (once): it is copied every tick and
    /// sent to every late joiner
    inline constexpr std::size_t InstanceStateWarnBytes = 256u * 1024u;

    /// Those of `plugins` that have state callbacks, ordered by name, one per name, at most
    /// PluginRegistry::MaxStatePlugins: the plugins whose own state is in snapshots and the state hash
    [[nodiscard]] std::vector<const Plugin *> StatefulPlugins(std::span<const Plugin *const> plugins);

    /// Those of `plugins` a session's peers must run alike (Plugin::IsStateful: state callbacks, or a component type with
    /// instance state callbacks), ordered by name, one per name, at most PluginRegistry::MaxStatePlugins: what a Join and
    /// a Spectate list (ToPluginVersions)
    [[nodiscard]] std::vector<const Plugin *> HandshakePlugins(std::span<const Plugin *const> plugins);

    /// StatefulPlugins of every plugin loaded in this process
    [[nodiscard]] std::vector<const Plugin *> LoadedStatefulPlugins();

    /// One line for each of `plugins` that has no state callbacks, naming it: what a deterministic or rollback session
    /// warns with
    [[nodiscard]] std::vector<std::string> MissingStateWarnings(std::span<const Plugin *const> plugins);

    /**
     * Replaces `out` with what the plugin's save callback writes, at most `limit` bytes. An error names the plugin: it
     * has no callbacks, its callback failed (with its message), or it wrote a null pointer or past the limit (whatever
     * it returned). `out` is then of no use.
     */
    [[nodiscard]] std::expected<void, std::string> SaveState(const Plugin &plugin, std::vector<std::byte> &out,
                                                             std::size_t limit = MaxStateBytes);

    /// Hands saved bytes to the plugin's load callback; an error names the plugin and holds its message
    [[nodiscard]] std::expected<void, std::string> LoadState(const Plugin &plugin, std::span<const std::byte> bytes);

    /// The plugin's own hash of its state; an error names the plugin and holds its message
    [[nodiscard]] std::expected<std::uint64_t, std::string> HashState(const Plugin &plugin);

    /**
     * Appends what the type's save_instance writes for `instance` to `out`, at most `limit` bytes (and at most
     * MaxInstanceStateBytes), and returns how many. `out` keeps its earlier bytes, so one buffer can hold a whole
     * snapshot's instances. An error names the plugin component: no instance state callbacks, a null instance, its
     * callback failed (with its message), or it wrote a null pointer or past the limit; `out` is then as it was.
     */
    [[nodiscard]] std::expected<std::size_t, std::string> SaveInstanceState(const PluginComponentType &type,
                                                                           void *instance, std::vector<std::byte> &out,
                                                                           std::size_t limit = MaxInstanceStateBytes);

    /// Hands saved bytes to the type's load_instance; a null instance (bytes for a component that has none) is refused.
    /// An error names the plugin component and holds its message.
    [[nodiscard]] std::expected<void, std::string> LoadInstanceState(const PluginComponentType &type, void *instance,
                                                                     std::span<const std::byte> bytes);

    /// The type's hash_instance, or without one FNV-1a 64 of what save_instance writes (into `scratch`, replaced)
    [[nodiscard]] std::expected<std::uint64_t, std::string> HashInstanceState(const PluginComponentType &type,
                                                                             void *instance,
                                                                             std::vector<std::byte> &scratch);
}

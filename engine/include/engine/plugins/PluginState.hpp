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
    /// The most bytes the saves of all plugins in one snapshot may hold together
    inline constexpr std::size_t MaxTotalStateBytes = 2 * MaxStateBytes;

    /// Those of `plugins` that have state callbacks, ordered by name, one per name, at most
    /// PluginRegistry::MaxStatePlugins
    [[nodiscard]] std::vector<const Plugin *> StatefulPlugins(std::span<const Plugin *const> plugins);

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
}

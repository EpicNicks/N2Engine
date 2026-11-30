#include "engine/plugins/PluginState.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <string_view>

namespace N2Engine::Plugins
{
    namespace
    {
        /// Where a save callback writes
        struct Writer
        {
            std::vector<std::byte> *out = nullptr;
            std::size_t limit = 0;
            /// The first write that was refused (empty: none)
            std::string refusal;
        };

        /// n2_state_write_function. Nothing may be thrown back into the plugin.
        int Write(void *writer, const void *data, const std::uint64_t size)
        {
            if (writer == nullptr)
            {
                return 1;
            }
            Writer &target = *static_cast<Writer *>(writer);
            if (!target.refusal.empty())
            {
                return 1;
            }
            if (size == 0)
            {
                return 0;
            }
            try
            {
                if (data == nullptr)
                {
                    target.refusal = "it wrote from a null pointer";
                    return 1;
                }
                // out never grows past limit, so this cannot wrap
                if (size > static_cast<std::uint64_t>(target.limit - target.out->size()))
                {
                    target.refusal = std::format("it wrote more than the {} bytes there is room for (at most {} for one "
                                                 "plugin, {} for all of them together)",
                                                 target.limit, MaxStateBytes, MaxTotalStateBytes);
                    return 1;
                }
                const auto *const first = static_cast<const std::byte *>(data);
                target.out->insert(target.out->end(), first, first + static_cast<std::size_t>(size));
            }
            catch (...)
            {
                target.refusal = "out of memory";
                return 1;
            }
            return 0;
        }

        using ErrorText = std::array<char, N2_PLUGIN_ERROR_CAPACITY>;

        std::string NoCallbacks(const Plugin &plugin)
        {
            return std::format("native plugin '{}' has no state callbacks", plugin.name);
        }

        /// Runs one callback (`call` gets the error array); an error holds its message
        template <typename Call>
        std::expected<void, std::string> Invoke(const Plugin &plugin, const std::string_view what, Call &&call)
        {
            ErrorText error{};
            int code = 0;
            try
            {
                code = call(error.data(), static_cast<std::uint32_t>(error.size()));
            }
            catch (const std::exception &e)
            {
                // Against the interface's rules, and not safe across every compiler; reported where it can be
                return std::unexpected(
                    std::format("native plugin '{}': its {} callback threw: {}", plugin.name, what, e.what()));
            }
            catch (...)
            {
                return std::unexpected(std::format("native plugin '{}': its {} callback threw", plugin.name, what));
            }
            error.back() = '\0';
            if (code != 0)
            {
                return std::unexpected(std::format("native plugin '{}': its {} callback failed: {}", plugin.name, what,
                                                   error.front() != '\0' ? error.data() : "no reason given"));
            }
            return {};
        }
    }

    std::vector<const Plugin *> StatefulPlugins(const std::span<const Plugin *const> plugins)
    {
        std::vector<const Plugin *> stateful;
        for (const Plugin *const plugin : plugins)
        {
            if (plugin != nullptr && plugin->state.has_value())
            {
                stateful.push_back(plugin);
            }
        }
        std::ranges::stable_sort(stateful, [](const Plugin *a, const Plugin *b) { return a->name < b->name; });
        const auto repeated =
            std::ranges::unique(stateful, [](const Plugin *a, const Plugin *b) { return a->name == b->name; });
        stateful.erase(repeated.begin(), repeated.end());
        if (stateful.size() > PluginRegistry::MaxStatePlugins)
        {
            stateful.resize(PluginRegistry::MaxStatePlugins);
        }
        return stateful;
    }

    std::vector<const Plugin *> LoadedStatefulPlugins()
    {
        const std::vector<const Plugin *> loaded = PluginRegistry::Instance().Loaded();
        return StatefulPlugins(loaded);
    }

    std::vector<std::string> MissingStateWarnings(const std::span<const Plugin *const> plugins)
    {
        std::vector<std::string> lines;
        for (const Plugin *const plugin : plugins)
        {
            if (plugin != nullptr && !plugin->state.has_value())
            {
                lines.push_back(std::format(
                    "native plugin '{}' registers no state callbacks: whatever it keeps between calls is in no snapshot "
                    "and no state hash, so a rollback does not rewind it, a late joiner or spectator does not receive it "
                    "and a difference between peers goes unnoticed (docs/netcode.html#plugin-state)",
                    plugin->name));
            }
        }
        return lines;
    }

    std::expected<void, std::string> SaveState(const Plugin &plugin, std::vector<std::byte> &out, const std::size_t limit)
    {
        out.clear();
        if (!plugin.state.has_value())
        {
            return std::unexpected(NoCallbacks(plugin));
        }
        Writer writer{&out, std::min(limit, MaxStateBytes), {}};
        const n2_state_hooks &hooks = *plugin.state;
        auto saved = Invoke(plugin, "save", [&](char *error, const std::uint32_t capacity)
        { return hooks.save(hooks.user, &Write, &writer, error, capacity); });
        // A refused write first: it is the cause when the callback then fails, and a failure when it does not
        if (!writer.refusal.empty())
        {
            return std::unexpected(std::format("native plugin '{}': its save failed: {}", plugin.name, writer.refusal));
        }
        return saved;
    }

    std::expected<void, std::string> LoadState(const Plugin &plugin, const std::span<const std::byte> bytes)
    {
        if (!plugin.state.has_value())
        {
            return std::unexpected(NoCallbacks(plugin));
        }
        const n2_state_hooks &hooks = *plugin.state;
        return Invoke(plugin, "load", [&](char *error, const std::uint32_t capacity)
        { return hooks.load(hooks.user, bytes.data(), static_cast<std::uint64_t>(bytes.size()), error, capacity); });
    }

    std::expected<std::uint64_t, std::string> HashState(const Plugin &plugin)
    {
        if (!plugin.state.has_value())
        {
            return std::unexpected(NoCallbacks(plugin));
        }
        const n2_state_hooks &hooks = *plugin.state;
        std::uint64_t hash = 0;
        auto hashed = Invoke(plugin, "hash", [&](char *error, const std::uint32_t capacity)
        { return hooks.hash(hooks.user, &hash, error, capacity); });
        if (!hashed.has_value())
        {
            return std::unexpected(std::move(hashed.error()));
        }
        return hash;
    }
}

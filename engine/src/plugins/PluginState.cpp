#include "engine/plugins/PluginState.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <string_view>
#include <utility>

namespace N2Engine::Plugins
{
    namespace
    {
        /// Where a save callback writes: appended to `out` from `start`, at most `limit` bytes from there
        struct Writer
        {
            std::vector<std::byte> *out = nullptr;
            std::size_t start = 0;
            std::size_t limit = 0;
            /// What the limit is, for the refusal
            const char *limitText = "";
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
                // out never grows past start + limit, so this cannot wrap
                const std::size_t written = target.out->size() - target.start;
                if (size > static_cast<std::uint64_t>(target.limit - written))
                {
                    target.refusal = std::format("it wrote more than the {} bytes there is room for ({})", target.limit,
                                                 target.limitText);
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

        /// The limit text of one plugin's own state, made once: a save runs every tick
        const std::string &PluginLimitText()
        {
            static const std::string text =
                std::format("at most {} for one plugin, {} for all plugins and component instances together",
                            MaxStateBytes, MaxTotalStateBytes);
            return text;
        }

        /// The limit text of one component instance's state, made once
        const std::string &InstanceLimitText()
        {
            static const std::string text = std::format("at most {} for one component instance, {} for all plugins and "
                                                        "component instances together",
                                                        MaxInstanceStateBytes, MaxTotalStateBytes);
            return text;
        }

        /// Runs one callback (`call` gets the error array); an error holds its message. `who()` names what it belongs to
        /// ("native plugin 'x'" or "plugin component 'x.y'"), made only for an error: a save runs every tick
        template <typename Who, typename Call>
        std::expected<void, std::string> InvokeFor(const Who &who, const std::string_view what, Call &&call)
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
                return std::unexpected(std::format("{}: its {} callback threw: {}", who(), what, e.what()));
            }
            catch (...)
            {
                return std::unexpected(std::format("{}: its {} callback threw", who(), what));
            }
            error.back() = '\0';
            if (code != 0)
            {
                return std::unexpected(std::format("{}: its {} callback failed: {}", who(), what,
                                                   error.front() != '\0' ? error.data() : "no reason given"));
            }
            return {};
        }

        template <typename Call>
        std::expected<void, std::string> Invoke(const Plugin &plugin, const std::string_view what, Call &&call)
        {
            return InvokeFor([&plugin] { return std::format("native plugin '{}'", plugin.name); }, what,
                             std::forward<Call>(call));
        }

        std::string ComponentLabel(const PluginComponentType &type)
        {
            return std::format("plugin component '{}'", type.typeName.empty() ? type.name : type.typeName);
        }

        /// FNV-1a 64 of saved bytes: an instance's hash when its type has no hash_instance
        std::uint64_t HashBytes(const std::span<const std::byte> bytes)
        {
            std::uint64_t hash = 14695981039346656037ull;
            for (const std::byte byte : bytes)
            {
                hash = (hash ^ static_cast<std::uint64_t>(byte)) * 1099511628211ull;
            }
            return hash;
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

    std::vector<const Plugin *> HandshakePlugins(const std::span<const Plugin *const> plugins)
    {
        std::vector<const Plugin *> listed;
        for (const Plugin *const plugin : plugins)
        {
            if (plugin != nullptr && plugin->IsStateful())
            {
                listed.push_back(plugin);
            }
        }
        std::ranges::stable_sort(listed, [](const Plugin *a, const Plugin *b) { return a->name < b->name; });
        const auto repeated =
            std::ranges::unique(listed, [](const Plugin *a, const Plugin *b) { return a->name == b->name; });
        listed.erase(repeated.begin(), repeated.end());
        if (listed.size() > PluginRegistry::MaxStatePlugins)
        {
            listed.resize(PluginRegistry::MaxStatePlugins);
        }
        return listed;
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
        Writer writer{&out, 0, std::min(limit, MaxStateBytes), PluginLimitText().c_str(), {}};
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

    std::expected<std::size_t, std::string> SaveInstanceState(const PluginComponentType &type, void *instance,
                                                              std::vector<std::byte> &out, const std::size_t limit)
    {
        if (!type.HasInstanceState())
        {
            return std::unexpected(std::format("{} has no instance state callbacks", ComponentLabel(type)));
        }
        if (instance == nullptr)
        {
            return std::unexpected(std::format("{}: no instance to save", ComponentLabel(type)));
        }
        const std::size_t start = out.size();
        Writer writer{&out, start, std::min(limit, MaxInstanceStateBytes), InstanceLimitText().c_str(), {}};
        const n2_component &functions = type.functions;
        const auto label = [&type] { return ComponentLabel(type); };
        auto saved = InvokeFor(label, "save_instance", [&](char *error, const std::uint32_t capacity)
        { return functions.save_instance(instance, functions.user, &Write, &writer, error, capacity); });
        if (!writer.refusal.empty())
        {
            out.resize(start);
            return std::unexpected(
                std::format("{}: its save_instance failed: {}", ComponentLabel(type), writer.refusal));
        }
        if (!saved.has_value())
        {
            out.resize(start);
            return std::unexpected(std::move(saved.error()));
        }
        return out.size() - start;
    }

    std::expected<void, std::string> LoadInstanceState(const PluginComponentType &type, void *instance,
                                                       const std::span<const std::byte> bytes)
    {
        if (!type.HasInstanceState())
        {
            return std::unexpected(std::format("{} has no instance state callbacks", ComponentLabel(type)));
        }
        if (instance == nullptr)
        {
            return std::unexpected(std::format("{}: saved instance state for a component that has no instance (its "
                                               "create_instance returned null, or it has not started)",
                                               ComponentLabel(type)));
        }
        if (bytes.size() > MaxInstanceStateBytes)
        {
            return std::unexpected(std::format("{}: its saved instance state is larger than {} bytes",
                                               ComponentLabel(type), MaxInstanceStateBytes));
        }
        const n2_component &functions = type.functions;
        const auto label = [&type] { return ComponentLabel(type); };
        return InvokeFor(label, "load_instance", [&](char *error, const std::uint32_t capacity)
        {
            return functions.load_instance(instance, functions.user, bytes.data(),
                                           static_cast<std::uint64_t>(bytes.size()), error, capacity);
        });
    }

    std::expected<std::uint64_t, std::string> HashInstanceState(const PluginComponentType &type, void *instance,
                                                                std::vector<std::byte> &scratch)
    {
        if (!type.HasInstanceState())
        {
            return std::unexpected(std::format("{} has no instance state callbacks", ComponentLabel(type)));
        }
        if (instance == nullptr)
        {
            return std::unexpected(std::format("{}: no instance to hash", ComponentLabel(type)));
        }
        const n2_component &functions = type.functions;
        if (functions.hash_instance == nullptr)
        {
            scratch.clear();
            const auto saved = SaveInstanceState(type, instance, scratch);
            if (!saved.has_value())
            {
                return std::unexpected(saved.error());
            }
            return HashBytes(scratch);
        }
        std::uint64_t hash = 0;
        const auto label = [&type] { return ComponentLabel(type); };
        auto hashed = InvokeFor(label, "hash_instance", [&](char *error, const std::uint32_t capacity)
        { return functions.hash_instance(instance, functions.user, &hash, error, capacity); });
        if (!hashed.has_value())
        {
            return std::unexpected(std::move(hashed.error()));
        }
        return hash;
    }
}

#include "InstanceState.hpp"

#include <algorithm>
#include <format>

#include "engine/animation/Animator.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"

namespace N2Engine::Network::InstanceState
{
    namespace
    {
        const Plugins::PluginComponent *PluginOf(const Component &component)
        {
            const auto *const plugin = dynamic_cast<const Plugins::PluginComponent *>(&component);
            return plugin != nullptr && plugin->GetType() != nullptr && plugin->GetType()->HasInstanceState() ? plugin : nullptr;
        }
        Plugins::PluginComponent *PluginOf(Component &component)
        {
            return const_cast<Plugins::PluginComponent *>(PluginOf(static_cast<const Component &>(component)));
        }
    }

    bool Any() { return Plugins::PluginRegistry::Instance().HasComponentState() || Animation::Animator::AnySimulationState(); }

    bool Covers(const Component &component)
    {
        if (PluginOf(component) != nullptr)
        {
            return true;
        }
        const auto *const animator = dynamic_cast<const Animation::Animator *>(&component);
        return animator != nullptr && animator->HasSimulationState();
    }

    bool Exists(const Component &component)
    {
        const Plugins::PluginComponent *const plugin = PluginOf(component);
        return plugin == nullptr || plugin->GetInstance() != nullptr;
    }

    std::string NameOf(const Component &component)
    {
        const Plugins::PluginComponent *const plugin = PluginOf(component);
        return plugin != nullptr ? plugin->GetType()->typeName : component.GetTypeName();
    }

    std::expected<std::size_t, std::string> Save(Component &component, std::vector<std::byte> &out, const std::size_t limit)
    {
        if (Plugins::PluginComponent *const plugin = PluginOf(component))
        {
            return Plugins::SaveInstanceState(*plugin->GetType(), plugin->GetInstance(), out, limit);
        }
        const std::size_t start = out.size();
        static_cast<const Animation::Animator &>(component).SaveSimulationState(out);
        const std::size_t size = out.size() - start;
        if (size > std::min(limit, Plugins::MaxInstanceStateBytes))
        {
            out.resize(start);
            return std::unexpected(std::format("{}: its state of {} bytes is over the limit", component.GetTypeName(), size));
        }
        return size;
    }

    std::expected<void, std::string> Load(Component &component, const std::span<const std::byte> bytes)
    {
        if (Plugins::PluginComponent *const plugin = PluginOf(component))
        {
            return Plugins::LoadInstanceState(*plugin->GetType(), plugin->GetInstance(), bytes);
        }
        return static_cast<Animation::Animator &>(component).LoadSimulationState(bytes);
    }

    std::expected<void, std::string> Reset(Component &component)
    {
        if (Plugins::PluginComponent *const plugin = PluginOf(component))
        {
            return plugin->ResetInstanceState();
        }
        return static_cast<Animation::Animator &>(component).ResetSimulationState();
    }

    std::expected<std::uint64_t, std::string> Hash(Component &component, std::vector<std::byte> &scratch)
    {
        if (Plugins::PluginComponent *const plugin = PluginOf(component))
        {
            return Plugins::HashInstanceState(*plugin->GetType(), plugin->GetInstance(), scratch);
        }
        scratch.clear();
        static_cast<const Animation::Animator &>(component).SaveSimulationState(scratch);
        std::uint64_t hash = 14695981039346656037ull; // FNV-1a, as for a plugin without hash_instance
        for (const std::byte byte : scratch)
        {
            hash = (hash ^ std::to_integer<std::uint64_t>(byte)) * 1099511628211ull;
        }
        return hash;
    }
}

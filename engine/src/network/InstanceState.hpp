#pragma once

// The state of its own that a component on a net object's root keeps out of its replicated fields, for rollback snapshots and
// the state hash (docs/netcode.html#component-state): a plugin component's instance, and a simulated Animator.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace N2Engine
{
    class Component;
}

namespace N2Engine::Network::InstanceState
{
    /// Whether some component may have one: when not, nobody has to look
    [[nodiscard]] bool Any();
    /// Whether snapshots and the hash cover this one
    [[nodiscard]] bool Covers(const Component &component);
    /// Whether it has one now. A plugin component has none when create_instance made none.
    [[nodiscard]] bool Exists(const Component &component);
    /// How the messages and the hash name it
    [[nodiscard]] std::string NameOf(const Component &component);

    // For a component that Covers and Exists say yes to
    [[nodiscard]] std::expected<std::size_t, std::string> Save(Component &component, std::vector<std::byte> &out, std::size_t limit);
    [[nodiscard]] std::expected<void, std::string> Load(Component &component, std::span<const std::byte> bytes);
    /// Back to how a fresh one starts
    [[nodiscard]] std::expected<void, std::string> Reset(Component &component);
    [[nodiscard]] std::expected<std::uint64_t, std::string> Hash(Component &component, std::vector<std::byte> &scratch);
}

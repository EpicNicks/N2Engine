#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    class Entities;
}

namespace N2Engine::Plugins
{
    struct Plugin;

    /// An entity component type a plugin registered (n2_entity_component; docs/entities.html#plugins)
    struct PluginEntityType
    {
        ECS::ComponentDesc desc; ///< its name is the plugin's own ("Heat") until the plugin has loaded, then "<plugin>.Heat"
        n2_entity_type *out = nullptr; ///< where the plugin wants the type written
    };

    /// A system a plugin registered (n2_system)
    struct PluginSystem
    {
        std::string name; ///< the plugin's own ("Cool"); a store has it as "<plugin>.Cool"
        std::uint32_t stage = N2_STAGE_FIXED;
        int order = 0;
        bool serial = false;
        std::vector<std::string> writes; ///< as the plugin names them
        std::vector<std::string> reads;
        std::vector<std::string> without;
        n2_system_function update = nullptr;
        void *user = nullptr;
    };

    /// Checks and copies a description, or says what is wrong with it
    [[nodiscard]] std::expected<PluginEntityType, std::string> ReadPluginEntityType(const n2_entity_component *component);
    [[nodiscard]] std::expected<PluginSystem, std::string> ReadPluginSystem(const n2_system *system);

    /// Registers the types of a plugin that is about to be loaded under their full names, and gives the plugin their
    /// numbers; the reason when one is refused (a name that a test's earlier plugin has with another layout)
    [[nodiscard]] std::optional<std::string> RegisterPluginEntityTypes(Plugin &plugin);

    /// The type a plugin means: its own, the engine's, or the one of a full name. Invalid when there is none.
    [[nodiscard]] ECS::ComponentId FindEntityType(std::string_view plugin, std::string_view name);

    /// Adds the systems of every loaded plugin to a new store. One that names a type nobody has is left out, with an error.
    void AddPluginSystems(ECS::Entities &entities);
}

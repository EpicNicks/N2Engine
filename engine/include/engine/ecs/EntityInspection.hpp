#pragma once

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/ecs/Entities.hpp"

/// What the editor protocol says of a scene's entities (docs/entities.html#editor). Main thread only.
namespace N2Engine::ECS
{
    /// "12:3", the slot and the generation: how a handle is written for a tool
    [[nodiscard]] std::string EntityToText(Entity entity);
    /// Nullopt for a text of another form. Whether there is such an entity is another question.
    [[nodiscard]] std::optional<Entity> EntityFromText(std::string_view text);

    /// The protocol's EntityComponentType: its fields as an inspector shows them, and what a new one holds
    [[nodiscard]] nlohmann::json DescribeType(const ComponentDesc &desc);
    /// {types, problems}: the types of the process and those that the project's Lua systems describe, which are not registered in
    /// a process that runs no scripts
    [[nodiscard]] nlohmann::json DescribeTypes();

    /// The protocol's StoreEntityList: how many entities have which components, and the handles of the first `most` that have
    /// all of `names`. `store` null: a scene without entities. The error is a name that no component has.
    [[nodiscard]] std::expected<nlohmann::json, std::string> ListEntities(const Entities *store, const std::vector<std::string> &names,
                                                                         std::size_t most);
    /// The protocol's StoreEntity: every component with its value, handles to other entities included. The entity is there.
    [[nodiscard]] nlohmann::json DescribeEntity(const Entities &store, Entity entity);
    /// Sets the fields that `value` names, as SetFromJson does, after adding the component if the entity has none. All or nothing:
    /// the error says what is wrong.
    [[nodiscard]] std::expected<void, std::string> SetEntityValue(Entities &store, Entity entity, const std::string &component,
                                                                  const nlohmann::json &value);
}

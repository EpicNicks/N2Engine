#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    class Entities;

    // Which entities are somewhere (docs/entities.html#queries). Each question looks at every entity that has a Position and
    // the components asked for, one after another: some microseconds for ten thousand. An entity is a ball of the radius in
    // its Body, or a point without one. They read the store, so a system may ask while nothing writes Position or Body.

    struct NearEntity
    {
        Entity entity;
        float distance = 0.0f; ///< to its edge; below 0 for a point inside it
    };

    /// Those whose edge is within `radius` of the point, the nearest first and at most `most`. Equally near ones are in the
    /// store's order.
    [[nodiscard]] std::vector<NearEntity> Near(const Entities &entities, const Position &point, float radius,
                                               std::span<const ComponentId> types = {},
                                               std::size_t most = static_cast<std::size_t>(-1));

    struct EntityRayHit
    {
        Entity entity;
        float distance = 0.0f;
        Position point{};
    };

    /// The first one with a Body that a ray meets. One that the ray starts in is not met, so an entity can look out of itself.
    /// `direction` needs no particular length; one of length 0 meets nothing.
    [[nodiscard]] std::optional<EntityRayHit> Raycast(const Entities &entities, const Position &from, const Position &direction,
                                                      float distance, std::span<const ComponentId> types = {});
}

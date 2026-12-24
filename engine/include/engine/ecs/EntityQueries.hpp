#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    class Entities;

    // Which entities are somewhere (docs/entities.html#queries). Each question looks at every entity that has a Position and
    // the components asked for, one after another: some microseconds for ten thousand. An entity is the box or capsule of its
    // BodyShape, else a ball of the radius in its Body, else a point. They read the store, so a system may ask while nothing
    // writes Position, Rotation, Body or BodyShape.

    enum class BodyShapeKind : std::int32_t
    {
        Box = 0,
        Capsule = 1,
    };

    /**
     * What an entity is for Near and Raycast, when a ball does not do: a box, or a capsule that stands along its own y axis.
     * It turns with the entity's Rotation and, as Body does, takes no notice of Scale. Those that steer go by Body alone.
     */
    struct BodyShape
    {
        struct Three
        {
            float x = 0.0f, y = 0.0f, z = 0.0f;
        };
        std::int32_t kind = 0;               ///< a BodyShapeKind
        Three halfExtents{0.5f, 0.5f, 0.5f}; ///< of a box: from its middle to its sides
        float radius = 0.5f;                 ///< of a capsule
        float height = 2.0f;                 ///< of a capsule, with its round ends; never less than twice the radius
        Three offset{};                      ///< of its middle from the entity's Position; it turns with it
        static ComponentDesc Describe();
    };
    static_assert(sizeof(BodyShape) == 36);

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

    /// The first one with a Body or a BodyShape that a ray meets. One that the ray starts in is not met, so an entity can look out of itself.
    /// `direction` needs no particular length; one of length 0 meets nothing.
    [[nodiscard]] std::optional<EntityRayHit> Raycast(const Entities &entities, const Position &from, const Position &direction,
                                                      float distance, std::span<const ComponentId> types = {});
}

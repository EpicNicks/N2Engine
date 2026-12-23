#pragma once

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    class Entities;

    /// Where an entity is, in the world: entities have no parents
    struct Position
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        static ComponentDesc Describe();
    };

    struct Rotation
    {
        float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
        static ComponentDesc Describe();
    };

    struct Scale
    {
        float x = 1.0f, y = 1.0f, z = 1.0f;
        static ComponentDesc Describe();
    };

    /// Units a second. MoveSystem adds it to Position each fixed tick.
    struct Velocity
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        static ComponentDesc Describe();
    };

    /// Seconds left. LifetimeSystem counts it down each fixed tick and destroys the entity at 0.
    struct Lifetime
    {
        float seconds = 1.0f;
        static ComponentDesc Describe();
    };

    /// What a Crowd multiplies its colour by for this entity. (A Crowd multiplies its size by Scale's x and y.)
    struct Tint
    {
        float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
        static ComponentDesc Describe();
    };

    /// Registers the component types above by name, which otherwise happens when each is first used
    void RegisterBuiltInTypes();

    /// Adds MoveSystem and LifetimeSystem, both at SystemStage::Fixed and EntitySystem::kEngineOrder
    void AddBuiltInSystems(Entities &entities);
}

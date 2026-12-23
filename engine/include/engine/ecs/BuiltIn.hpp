#pragma once

#include <cstddef>
#include <cstdint>

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    class Entities;
    class EntityTemplate;

    /// Where an entity is, in the world, also when it has a Parent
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

    /// Units a second. MoveSystem adds it to Position each fixed tick, MoveAttachedSystem to the position in Parent of an entity
    /// that has one.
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

    /**
     * The entity follows another one: `position`, `rotation` and `scale` are relative to it, and AttachSystem writes the
     * entity's own Position, Rotation and Scale from them each fixed tick, adding those it does not have. When the parent is
     * gone the entity is destroyed. Without a parent (a null `entity`) they are its place in the world.
     */
    struct Parent
    {
        Entity entity{};
        Position position{};
        Rotation rotation{};
        Scale scale{};
        static ComponentDesc Describe();

        /// An entity with more ancestors than this is destroyed: as deep as a scene file may nest objects
        static constexpr std::size_t kMaxDepth = 512;
    };

    /// Why an entity cannot be where its Parent says
    enum class AttachProblem : std::uint8_t
    {
        None,
        ParentGone, ///< an ancestor is not alive
        TooDeep,    ///< more than Parent::kMaxDepth ancestors, or the parents go round in a circle
    };

    /// The place in the world that `parent` gives an entity, by what its ancestors say now
    AttachProblem PlaceOf(const Entities &entities, const Parent &parent, Position &position, Rotation &rotation, Scale &scale);

    // For whoever makes or changes entities outside a system, so that one with a Parent is not at the wrong place until the
    // next tick. With a problem they change nothing.

    /// Gives a template that has a Parent the Position, Rotation and Scale that come of it
    AttachProblem Place(EntityTemplate &with, const Entities &entities);
    /// Sets the Parent of an entity that is alive, and its Position, Rotation and Scale. TooDeep when `entity` is an
    /// ancestor of the new parent, or is it.
    AttachProblem Attach(Entities &entities, Entity entity, const Parent &parent);
    /// "its parent is gone", for a message. "" for None.
    const char *ToString(AttachProblem problem);

    /// Registers the component types above by name, which otherwise happens when each is first used
    void RegisterBuiltInTypes();

    /// Adds MoveSystem, MoveAttachedSystem, LifetimeSystem and AttachSystem, in this order, all at SystemStage::Fixed and
    /// EntitySystem::kEngineOrder
    void AddBuiltInSystems(Entities &entities);
}

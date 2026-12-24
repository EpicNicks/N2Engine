#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <math/UUID.hpp>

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

    /// What a Crowd, or the drawing of a Look or Sprite, multiplies the colour by for this entity. (A Crowd multiplies its size by Scale's x and y.)
    struct Tint
    {
        float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
        static ComponentDesc Describe();
    };

    /**
     * What an entity is drawn as, at its Position, Rotation and Scale (docs/entities.html#look): a mesh and the material of
     * each of its first four submeshes. A null material, and every submesh past the fourth, is drawn lit white
     * (Rendering::Material::GetDefault). Entities that look the same are drawn together.
     */
    struct Look
    {
        Math::UUID mesh{};
        Math::UUID material{};
        Math::UUID material2{};
        Math::UUID material3{};
        Math::UUID material4{};
        static constexpr std::size_t kMaterials = 4;
        [[nodiscard]] const Math::UUID &Material(const std::size_t submesh) const
        {
            return submesh == 0 ? material : submesh == 1 ? material2 : submesh == 2 ? material3 : material4;
        }
        bool operator==(const Look &) const = default;
        static ComponentDesc Describe();
    };

    /**
     * The entity is drawn as a flat picture in its x, y plane, at its Position, Rotation and Scale and in the colour of its
     * Tint (docs/entities.html#sprite), as a Sprite2D is: blended, both faces, by `sortingOrder` and then by depth among the
     * other sprites of the scene.
     */
    struct Sprite
    {
        struct Two
        {
            float x = 0.0f, y = 0.0f;
        };
        Math::UUID texture{}; ///< an image; none is a plain rectangle
        Two size{1.0f, 1.0f};
        Two pivot{0.5f, 0.5f}; ///< where the entity's position is within the size: (0, 0) is the lower left corner
        Two regionOffset{};    ///< the part of the texture shown, in uv with v up: its lower left corner, and its size
        Two regionSize{1.0f, 1.0f};
        std::int32_t sortingOrder = 0; ///< lower draws first, so further back
        bool flipX = false;            ///< around the entity's position, as Sprite2D
        bool flipY = false;
        bool additive = false; ///< added to what is behind it, for glows, instead of mixed by alpha
        bool circle = false;   ///< a circle (an ellipse) of that size instead of a rectangle
        static ComponentDesc Describe();
    };
    static_assert(sizeof(Sprite) == 56);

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

    /**
     * The server of an authoritative session sends the entity to the clients, with those of its components that are sent, and
     * so it does with what has it for a Parent (docs/netcode.html#entities). Without a session it means nothing. A client gets
     * these from the server alone: those it makes itself are removed once it has joined.
     */
    struct Networked
    {
        /// The same number on the server and its clients, given by the server when it first looks at the entity; 0 until then
        std::int32_t id = 0;
        /// 0: every client has it. Else those whose observer (NetworkServer::SetObserver) is this near.
        float radius = 0.0f;
        /// How much sooner than others it goes when not everything that changed fits
        float priority = 1.0f;
        /// Change it when you put the entity somewhere else, and clients do not show it gliding there
        std::int32_t jump = 0;
        static ComponentDesc Describe();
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

    struct SteerNeighbour;
    /// Bodies that are no entities, which those that steer go round too: whoever keeps the list changes it between ticks
    using SteerGuests = std::shared_ptr<std::vector<SteerNeighbour>>;

    /// Adds SteerSystem (engine/ecs/Steering.hpp), MoveSystem, MoveAttachedSystem, LifetimeSystem and AttachSystem, in this
    /// order, all at SystemStage::Fixed and EntitySystem::kEngineOrder
    void AddBuiltInSystems(Entities &entities, SteerGuests guests = nullptr);
}

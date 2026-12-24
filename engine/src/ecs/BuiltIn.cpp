#include "engine/ecs/BuiltIn.hpp"

#include <cstddef>
#include <cstring>
#include <utility>

#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/ecs/Steering.hpp"

namespace N2Engine::ECS
{
    ComponentDesc Position::Describe()
    {
        return {.name = "Position", .fields = {{"value", FieldKind::Vector3, 0}}};
    }

    ComponentDesc Rotation::Describe()
    {
        return {.name = "Rotation", .fields = {{"value", FieldKind::Quaternion, 0}}};
    }

    ComponentDesc Scale::Describe()
    {
        return {.name = "Scale", .fields = {{"value", FieldKind::Vector3, 0}}};
    }

    ComponentDesc Velocity::Describe()
    {
        return {.name = "Velocity", .fields = {{"value", FieldKind::Vector3, 0}}};
    }

    ComponentDesc Lifetime::Describe()
    {
        return {.name = "Lifetime", .fields = {{"seconds", FieldKind::Float, 0}}};
    }

    ComponentDesc Tint::Describe()
    {
        return {.name = "Tint", .fields = {{"value", FieldKind::Color, 0}}};
    }

    ComponentDesc Look::Describe()
    {
        return {.name = "Look",
                .fields = {{"mesh", FieldKind::Asset, offsetof(Look, mesh)},
                           {"material", FieldKind::Asset, offsetof(Look, material)},
                           {"material2", FieldKind::Asset, offsetof(Look, material2)},
                           {"material3", FieldKind::Asset, offsetof(Look, material3)},
                           {"material4", FieldKind::Asset, offsetof(Look, material4)}}};
    }

    ComponentDesc Sprite::Describe()
    {
        return {.name = "Sprite",
                .fields = {{"texture", FieldKind::Asset, offsetof(Sprite, texture)},
                           {"size", FieldKind::Vector2, offsetof(Sprite, size)},
                           {"pivot", FieldKind::Vector2, offsetof(Sprite, pivot)},
                           {"regionOffset", FieldKind::Vector2, offsetof(Sprite, regionOffset)},
                           {"regionSize", FieldKind::Vector2, offsetof(Sprite, regionSize)},
                           {"sortingOrder", FieldKind::Int, offsetof(Sprite, sortingOrder)},
                           {"flipX", FieldKind::Bool, offsetof(Sprite, flipX)},
                           {"flipY", FieldKind::Bool, offsetof(Sprite, flipY)},
                           {"additive", FieldKind::Bool, offsetof(Sprite, additive)},
                           {"circle", FieldKind::Bool, offsetof(Sprite, circle)}}};
    }

    ComponentDesc Parent::Describe()
    {
        return {.name = "Parent",
                .fields = {{"entity", FieldKind::Entity, offsetof(Parent, entity)},
                           {"position", FieldKind::Vector3, offsetof(Parent, position)},
                           {"rotation", FieldKind::Quaternion, offsetof(Parent, rotation)},
                           {"scale", FieldKind::Vector3, offsetof(Parent, scale)}}};
    }

    ComponentDesc Networked::Describe()
    {
        return {.name = "Networked",
                .fields = {{"id", FieldKind::Int, offsetof(Networked, id)},
                           {"radius", FieldKind::Float, offsetof(Networked, radius)},
                           {"priority", FieldKind::Float, offsetof(Networked, priority)},
                           {"jump", FieldKind::Int, offsetof(Networked, jump)}}};
    }

    namespace
    {
        Position Rotated(const Rotation &by, const Position &v)
        {
            // v + 2w(q x v) + 2q x (q x v)
            const Position t{2.0f * (by.y * v.z - by.z * v.y), 2.0f * (by.z * v.x - by.x * v.z), 2.0f * (by.x * v.y - by.y * v.x)};
            return {v.x + by.w * t.x + (by.y * t.z - by.z * t.y), v.y + by.w * t.y + (by.z * t.x - by.x * t.z),
                    v.z + by.w * t.z + (by.x * t.y - by.y * t.x)};
        }

        Rotation Product(const Rotation &a, const Rotation &b)
        {
            return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
        }

        /// The space that children of an entity are in. Positions go through the axes, so that a turned child of an unevenly
        /// scaled parent is where the same objects would be; rotation and scale are products, as an entity has no shear.
        struct Space
        {
            Position x{1.0f, 0.0f, 0.0f}, y{0.0f, 1.0f, 0.0f}, z{0.0f, 0.0f, 1.0f};
            Position origin{};
            Rotation rotation{};
            Scale scale{};

            [[nodiscard]] Position At(const Position &p) const
            {
                return {origin.x + x.x * p.x + y.x * p.y + z.x * p.z, origin.y + x.y * p.x + y.y * p.y + z.y * p.z,
                        origin.z + x.z * p.x + y.z * p.y + z.z * p.z};
            }

            /// This space as seen from outside one that has this place
            void MoveInto(const Position &at, const Rotation &turned, const Scale &scaled)
            {
                const auto out = [&](const Position &v)
                { return Rotated(turned, {v.x * scaled.x, v.y * scaled.y, v.z * scaled.z}); };
                x = out(x);
                y = out(y);
                z = out(z);
                origin = out(origin);
                origin = {origin.x + at.x, origin.y + at.y, origin.z + at.z};
                rotation = Product(turned, rotation);
                scale = {scaled.x * scale.x, scaled.y * scale.y, scaled.z * scale.z};
            }
        };

        /// `child`: an entity that must not be among the ancestors
        AttachProblem SpaceOf(const Entities &entities, Entity entity, Space &space, const Entity child = {})
        {
            space = {};
            for (std::size_t depth = 0; entity != Entity{}; ++depth)
            {
                if (depth == Parent::kMaxDepth || entity == child)
                {
                    return AttachProblem::TooDeep;
                }
                if (const Parent *const parent = entities.Get<Parent>(entity))
                {
                    space.MoveInto(parent->position, parent->rotation, parent->scale);
                    entity = parent->entity;
                    continue;
                }
                if (!entities.IsAlive(entity))
                {
                    return AttachProblem::ParentGone;
                }
                const Position *const position = entities.Get<Position>(entity);
                const Rotation *const rotation = entities.Get<Rotation>(entity);
                const Scale *const scale = entities.Get<Scale>(entity);
                space.MoveInto(position != nullptr ? *position : Position{}, rotation != nullptr ? *rotation : Rotation{},
                               scale != nullptr ? *scale : Scale{});
                break;
            }
            return AttachProblem::None;
        }

        void PlaceIn(const Space &space, const Parent &parent, Position &position, Rotation &rotation, Scale &scale)
        {
            position = space.At(parent.position);
            rotation = Product(space.rotation, parent.rotation);
            scale = {space.scale.x * parent.scale.x, space.scale.y * parent.scale.y, space.scale.z * parent.scale.z};
        }

        /// It reads other entities while other chunks are written, and still no two threads meet: it reads the Parent of any
        /// entity, which nothing writes now, and the place of entities without one, and it writes only the place of those
        /// with one.
        void AttachChunk(const Entities &entities, const ChunkView &chunk)
        {
            const auto parents = chunk.Read<Parent>();
            const auto positions = chunk.TryWrite<Position>();
            const auto rotations = chunk.TryWrite<Rotation>();
            const auto scales = chunk.TryWrite<Scale>();
            Space space;
            Entity of; // whose space it is: children of one parent often lie together
            AttachProblem problem = AttachProblem::None;
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                if (parents[i].entity != of)
                {
                    of = parents[i].entity;
                    problem = SpaceOf(entities, of, space);
                }
                const Entity self = chunk.Handles()[i];
                if (problem != AttachProblem::None)
                {
                    chunk.Commands().Destroy(self);
                    continue;
                }
                Position position;
                Rotation rotation;
                Scale scale;
                PlaceIn(space, parents[i], position, rotation, scale);
                const auto give = [&](const auto &column, const auto &value)
                {
                    if (column.empty())
                    {
                        chunk.Commands().Set(self, value);
                    }
                    else
                    {
                        column[i] = value;
                    }
                };
                give(positions, position);
                give(rotations, rotation);
                give(scales, scale);
            }
        }
    }

    AttachProblem PlaceOf(const Entities &entities, const Parent &parent, Position &position, Rotation &rotation, Scale &scale)
    {
        Space space;
        const AttachProblem problem = SpaceOf(entities, parent.entity, space);
        if (problem == AttachProblem::None)
        {
            PlaceIn(space, parent, position, rotation, scale);
        }
        return problem;
    }

    AttachProblem Place(EntityTemplate &with, const Entities &entities)
    {
        const auto found = with.Values().find(IdOf<Parent>());
        if (found == with.Values().end())
        {
            return AttachProblem::None;
        }
        Parent parent;
        std::memcpy(&parent, found->second.data(), sizeof(parent));
        Position position;
        Rotation rotation;
        Scale scale;
        const AttachProblem problem = PlaceOf(entities, parent, position, rotation, scale);
        if (problem == AttachProblem::None)
        {
            with.With(position).With(rotation).With(scale);
        }
        return problem;
    }

    AttachProblem Attach(Entities &entities, const Entity entity, const Parent &parent)
    {
        Space space;
        const AttachProblem problem = SpaceOf(entities, parent.entity, space, entity);
        if (problem == AttachProblem::None)
        {
            Position position;
            Rotation rotation;
            Scale scale;
            PlaceIn(space, parent, position, rotation, scale);
            entities.Set(entity, Parent(parent)); // (a copy: it may lie in the store)
            entities.Set(entity, position);
            entities.Set(entity, rotation);
            entities.Set(entity, scale);
        }
        return problem;
    }

    const char *ToString(const AttachProblem problem)
    {
        switch (problem)
        {
        case AttachProblem::None:
            return "";
        case AttachProblem::ParentGone:
            return "its parent is gone";
        case AttachProblem::TooDeep:
            return "it has more than 512 ancestors, or is one of its own";
        }
        return "";
    }

    void RegisterBuiltInTypes()
    {
        static_cast<void>(IdOf<Position>());
        static_cast<void>(IdOf<Rotation>());
        static_cast<void>(IdOf<Scale>());
        static_cast<void>(IdOf<Velocity>());
        static_cast<void>(IdOf<Lifetime>());
        static_cast<void>(IdOf<Tint>());
        static_cast<void>(IdOf<Look>());
        static_cast<void>(IdOf<Sprite>());
        static_cast<void>(IdOf<Parent>());
        static_cast<void>(IdOf<Networked>());
        static_cast<void>(IdOf<Body>());
        static_cast<void>(IdOf<Steering>());
        static_cast<void>(IdOf<Seek>());
        static_cast<void>(IdOf<Flee>());
        static_cast<void>(IdOf<BodyShape>());
    }

    void AddBuiltInSystems(Entities &entities, SteerGuests guests)
    {
        RegisterBuiltInTypes();
        AddSteerSystem(entities, std::move(guests));
        entities.AddSystem({
            .name = "MoveSystem",
            .order = EntitySystem::kEngineOrder,
            .writes = {IdOf<Position>()},
            .reads = {IdOf<Velocity>()},
            .without = {IdOf<Parent>()},
            .update = [](const ChunkView &chunk)
            {
                const auto positions = chunk.Write<Position>();
                const auto velocities = chunk.Read<Velocity>();
                const float dt = chunk.DeltaTime();
                for (std::size_t i = 0; i < chunk.Count(); ++i)
                {
                    positions[i].x += velocities[i].x * dt;
                    positions[i].y += velocities[i].y * dt;
                    positions[i].z += velocities[i].z * dt;
                }
            },
        });
        entities.AddSystem({
            .name = "MoveAttachedSystem",
            .order = EntitySystem::kEngineOrder,
            .writes = {IdOf<Parent>()},
            .reads = {IdOf<Velocity>()},
            .update = [](const ChunkView &chunk)
            {
                const auto parents = chunk.Write<Parent>();
                const auto velocities = chunk.Read<Velocity>();
                const float dt = chunk.DeltaTime();
                for (std::size_t i = 0; i < chunk.Count(); ++i)
                {
                    parents[i].position.x += velocities[i].x * dt;
                    parents[i].position.y += velocities[i].y * dt;
                    parents[i].position.z += velocities[i].z * dt;
                }
            },
        });
        entities.AddSystem({
            .name = "LifetimeSystem",
            .order = EntitySystem::kEngineOrder,
            .writes = {IdOf<Lifetime>()},
            .update = [](const ChunkView &chunk)
            {
                const auto lifetimes = chunk.Write<Lifetime>();
                for (std::size_t i = 0; i < chunk.Count(); ++i)
                {
                    lifetimes[i].seconds -= chunk.DeltaTime();
                    if (lifetimes[i].seconds <= 0.0f)
                    {
                        chunk.Commands().Destroy(chunk.Handles()[i]);
                    }
                }
            },
        });
        // Last: the children of an entity whose time is up go in the same tick
        entities.AddSystem({
            .name = "AttachSystem",
            .order = EntitySystem::kEngineOrder,
            .reads = {IdOf<Parent>()},
            .optional = {IdOf<Position>(), IdOf<Rotation>(), IdOf<Scale>()},
            .update = [&entities](const ChunkView &chunk) { AttachChunk(entities, chunk); },
        });
    }
}

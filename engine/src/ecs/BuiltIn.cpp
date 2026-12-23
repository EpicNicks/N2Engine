#include "engine/ecs/BuiltIn.hpp"

#include <cstddef>

#include "engine/ecs/Entities.hpp"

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

    void RegisterBuiltInTypes()
    {
        static_cast<void>(IdOf<Position>());
        static_cast<void>(IdOf<Rotation>());
        static_cast<void>(IdOf<Scale>());
        static_cast<void>(IdOf<Velocity>());
        static_cast<void>(IdOf<Lifetime>());
        static_cast<void>(IdOf<Tint>());
    }

    void AddBuiltInSystems(Entities &entities)
    {
        RegisterBuiltInTypes();
        entities.AddSystem({
            .name = "MoveSystem",
            .order = EntitySystem::kEngineOrder,
            .writes = {IdOf<Position>()},
            .reads = {IdOf<Velocity>()},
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
    }
}

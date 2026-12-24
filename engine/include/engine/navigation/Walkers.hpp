#pragma once

#include <optional>

#include "engine/ecs/Steering.hpp"

namespace N2Engine
{
    class Scene;
}

namespace N2Engine::AI
{
    /**
     * Where the NavAgents of a scene are at the beginning of a fixed tick. They go round each other by that, and round the
     * entities with a Body, so the order in which they walk does not matter. The entities that steer get the agents from here.
     */
    class Walkers
    {
    public:
        /// How far an agent looks at most, in units
        static constexpr float kMostReach = 100.0f;

        /// Scene::FixedUpdate calls it before any component's tick
        void Begin(const Scene &scene);

        /// Those an agent goes round; nothing when no agent does
        [[nodiscard]] const ECS::SteerField *Field() const { return _field ? &*_field : nullptr; }
        /// The agents, for SteerSystem
        [[nodiscard]] const ECS::SteerGuests &Guests() const { return _guests; }

    private:
        ECS::SteerGuests _guests = std::make_shared<std::vector<ECS::SteerNeighbour>>();
        std::optional<ECS::SteerField> _field;
    };
}

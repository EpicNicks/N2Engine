#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include <math/Vector3.hpp>

#include "engine/ecs/EntityTypes.hpp"
#include "engine/navigation/NavMesh.hpp"
#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine
{
    class Positionable;
    class Scene;
}

namespace N2Engine::AI
{
    class Walkers;

    /**
     * Walks its object to a place, along the NavMeshSurface it stands on (issue #563, docs/navigation.html), in fixed ticks.
     *
     * With a CharacterController on the same object it steers that, which then collides, falls and climbs as usual. Without,
     * it moves the object itself, along the surface of the mesh: nothing stops it but the mesh.
     *
     * It goes round the other agents, and round entities with a Body, by where they are at the beginning of the tick.
     *
     * What it is doing is its goal, the place it started from and the corner it goes to: replicated fields, so that a
     * rollback puts them back. The path follows from the two places and is found again when they change.
     *
     * On a client of a server the objects with a NetworkObject are the server's to move, and the agent leaves them alone.
     */
    class NavAgent final : public SerializableComponent
    {
    public:
        static constexpr bool IsSingleton = true;

        explicit NavAgent(GameObject &gameObject);
        ~NavAgent() override;

        /// The active agents of a scene
        [[nodiscard]] static std::vector<NavAgent *> In(const Scene &scene);

        [[nodiscard]] std::string GetTypeName() const override { return "NavAgent"; }

        void OnAttach() override;
        void OnDestroy() override;
        void OnFixedUpdate() override;

        /**
         * Starts to walk to `goal`. When it cannot be reached it walks to the nearest place that can (GetPathStatus says
         * Partial). False, and it goes on with what it was doing, when the goal or the agent is not near a mesh.
         */
        bool SetDestination(const Math::Vector3 &goal);
        /// Stands still and forgets the goal
        void Stop();
        [[nodiscard]] bool IsMoving() const { return _moving; }
        [[nodiscard]] Math::Vector3 GetDestination() const { return _goal; }
        [[nodiscard]] NavPathStatus GetPathStatus();
        /// How far it still has to walk; 0 when it does not
        [[nodiscard]] float GetRemainingDistance();
        /// The corners it still has to pass, the next one first
        [[nodiscard]] std::vector<Math::Vector3> GetCorners();
        /// Units a second, as of its last tick
        [[nodiscard]] Math::Vector3 GetVelocity() const { return _velocity; }

        /// One tick of `dt` seconds (OnFixedUpdate does it)
        void Step(float dt);

        // Settings, all saved with the scene

        float speed = 3.5f;             ///< units a second
        float acceleration = 20.0f;     ///< units a second, a second; 0: at full speed at once
        float turnSpeed = 360.0f;       ///< degrees a second towards where it goes (+Z in front); 0: it does not turn
        float stoppingDistance = 0.1f;  ///< it has arrived this far from its goal
        float radius = 0.5f;            ///< how much room it takes up for others that walk or steer; 0: they do not see it
        float lookAhead = 1.0f;         ///< it goes round whom it would run into within so many seconds; 0: through them
        float heightOffset = 0.0f;      ///< how high the object's origin is above the ground. A CharacterController knows itself.

    private:
        friend class Walkers;
        /// Where it stands
        [[nodiscard]] Math::Vector3 Foot(const Positionable &place) const;
        /// Whether those who stand at the goal leave it no place that is nearer
        [[nodiscard]] bool IsPlaceTaken(const Math::Vector3 &foot, float remaining, float dt);
        /// The path of _from and _goal; false when there is none
        bool FindPath();
        [[nodiscard]] float RemainingFrom(const Math::Vector3 &foot) const;
        [[nodiscard]] float Offset() const;

        // Replicated
        bool _moving = false;
        Math::Vector3 _from{0.0f, 0.0f, 0.0f};
        Math::Vector3 _goal{0.0f, 0.0f, 0.0f};
        int _corner = 1;
        float _pace = 0.0f;
        Math::Vector3 _velocity{0.0f, 0.0f, 0.0f};
        float _nearest = 0.0f; // what remained when it last got nearer to its goal; 0: it has just set out
        float _held = 0.0f;    // the seconds since then

        // Follows from those
        std::shared_ptr<const NavMesh> _mesh;
        std::vector<Math::Vector3> _corners;
        NavPathStatus _status = NavPathStatus::None;
        Math::Vector3 _foundFrom{0.0f, 0.0f, 0.0f};
        Math::Vector3 _foundGoal{0.0f, 0.0f, 0.0f};
        ECS::Entity _walker{}; // what it is called among the Walkers of this tick
        bool _listed = false;
    };
}

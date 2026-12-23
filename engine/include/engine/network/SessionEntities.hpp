#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "engine/ecs/EntitiesSnapshot.hpp"

namespace N2Engine::ECS
{
    class Entities;
}

namespace N2Engine::Network
{
    class NetworkWorld;

    /// The entities of a scene in a snapshot (WorldSnapshot::entities, docs/entities.html#rollback)
    struct EntitiesState
    {
        /// Which component the entities of a group belong to, in words that another machine understands
        struct Owner
        {
            std::uint32_t group = 0;
            std::uint32_t netId = 0; ///< of the net object it is on or under; 0: it is on a scene object
            std::uint32_t node = 0;  ///< under a net object: 0 its root, k the (k-1)th of GetChildrenRecursive
            std::string object;      ///< without a net object: the GameObject's id in the scene file
            std::uint32_t component = 0; ///< its place among the object's components

            friend bool operator==(const Owner &, const Owner &) = default;
        };

        /// False when the scene had none, and never had one
        bool present = false;
        ECS::EntitiesSnapshot store;
        std::vector<Owner> owners;
    };

    void SaveEntities(const NetworkWorld &world, EntitiesState &out);
    /// Back to a state of this world
    [[nodiscard]] std::expected<void, std::string> RestoreEntities(const NetworkWorld &world, const EntitiesState &from);
    /// A state of another machine's world, whose objects this one has by now: its groups go to the components here that they
    /// belong to there. A component that has none there never starts here.
    [[nodiscard]] std::expected<void, std::string> JoinEntities(const NetworkWorld &world, const EntitiesState &from);

    /**
     * A scene's entities while a lockstep or rollback session runs its ticks: they begin with the session, change in ticks
     * only, and components that make some (ECS::EntitySource) start at the end of a tick, in an order that is the same on
     * every machine. A net object that is despawned loses its entities at the end of that tick.
     */
    class SessionEntities
    {
    public:
        /// Empties the scene's store. The world must outlive this.
        explicit SessionEntities(const NetworkWorld &world);
        ~SessionEntities();
        SessionEntities(const SessionEntities &) = delete;
        SessionEntities &operator=(const SessionEntities &) = delete;

        /// Around a tick, from its first change to the simulation to after its last
        class Tick
        {
        public:
            explicit Tick(SessionEntities &session);
            ~Tick();
            Tick(const Tick &) = delete;
            Tick &operator=(const Tick &) = delete;
            /// The tick is done, with its objects attached, despawned and destroyed: starts and ends what they own
            void End();

        private:
            SessionEntities &_session;
        };

    private:
        [[nodiscard]] ECS::Entities *Store() const { return _lifetime.expired() ? nullptr : _store; }

        const NetworkWorld &_world;
        ECS::Entities *_store = nullptr;
        std::weak_ptr<const void> _lifetime;
        std::vector<std::string> _warned; // of FrameWritesOfTickState
    };
}

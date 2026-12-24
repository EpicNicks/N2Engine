#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"

namespace N2Engine::ECS
{
    class Entities;

    /**
     * How much room an entity takes up: a ball around its Position (docs/entities.html#steering). Those that steer keep off
     * it, and Near and Raycast (engine/ecs/EntityQueries.hpp) find it by its edge. It is not a collider: nothing is stopped.
     */
    struct Body
    {
        float radius = 0.5f;
        static ComponentDesc Describe();
    };

    /// The plane an entity steers in. The part of its velocity that leaves the plane is not touched: gravity can have that.
    enum class SteerPlane : std::int32_t
    {
        Ground = 0,  ///< x and z
        Picture = 1, ///< x and y, for 2D games
        Space = 2,   ///< x, y and z. It keeps its spacing there, and does not look ahead.
    };

    /**
     * SteerSystem sets the entity's Velocity each fixed tick, before MoveSystem: to where Seek and Flee want it, and past
     * the others with a Body. With neither it stands, and makes room. Not for an entity with a Parent.
     */
    struct Steering
    {
        float speed = 3.5f;         ///< the most, in units a second
        float acceleration = 20.0f; ///< units a second, a second; 0: at once
        float spacing = 0.25f;      ///< how much room it likes between its Body and another; 0: it may touch
        float lookAhead = 1.0f;     ///< it goes round whom it would run into within so many seconds; 0: it does not
        float turnSpeed = 0.0f;     ///< degrees a second its Rotation turns to where it goes; 0: it does not (nor in Space)
        std::int32_t plane = 0;     ///< a SteerPlane
        static ComponentDesc Describe();
    };

    struct SteerPoint
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    /// Steer to a place, or after another entity
    struct Seek
    {
        SteerPoint target{};
        Entity entity{};               ///< when it is alive, `target` is set to where it is: once it is gone, that is where it was last
        float slowingDistance = 1.0f;  ///< it slows down from this far
        float stoppingDistance = 0.1f; ///< and stands from this far
        static ComponentDesc Describe();
    };

    /// Steer away from a place, or from another entity
    struct Flee
    {
        SteerPoint from{};
        Entity entity{};         ///< as in Seek, for `from`
        float distance = 10.0f; ///< farther away than this it does not mind
        static ComponentDesc Describe();
    };

    /// One of those that others go round
    struct SteerNeighbour
    {
        SteerPoint position{};
        SteerPoint velocity{};
        float radius = 0.0f;
        bool yields = false; ///< it looks ahead itself, so each goes half of the way round
        Entity entity{};     ///< none for what is not an entity
    };

    /// Where one wants to go, and how it treats its neighbours
    struct SteerWish
    {
        SteerPoint position{};
        SteerPoint velocity{};
        SteerPoint wanted{}; ///< the velocity it would have if it were alone
        float speed = 0.0f;  ///< the most
        float radius = 0.0f;
        float spacing = 0.0f;
        float lookAhead = 0.0f;
        SteerPlane plane = SteerPlane::Ground;
        Entity entity{}; ///< itself: it is no neighbour of its own
    };

    /**
     * Bodies sorted by where they are, to find those near a point quickly. The result depends on the bodies and the order they
     * were added in, not on the processor.
     */
    class SteerField
    {
    public:
        /// How many others one looks at, the nearest
        static constexpr std::size_t kMost = 10;

        void Clear();
        void Add(const SteerNeighbour &body);
        /// To be called after the last Add. `reach`: how far most searches go.
        void Sort(SteerPlane plane, float reach);
        [[nodiscard]] std::size_t Count() const { return _bodies.size(); }
        [[nodiscard]] const SteerNeighbour &Get(const std::size_t index) const { return _bodies[index]; }

        /// The bodies whose edge is within `reach` of the point, in the plane: the nearest by their edge first, written as
        /// indices. Returns how many. Safe from several threads.
        std::size_t Nearest(const SteerPoint &point, float reach, std::span<std::uint32_t, kMost> found, Entity but = {}) const;

        /// The velocity closest to the wanted one that keeps clear of the others for `lookAhead` seconds, if there is one
        [[nodiscard]] SteerPoint Steer(const SteerWish &wish, float dt) const;

    private:
        [[nodiscard]] std::int32_t CellOf(float value) const;
        [[nodiscard]] std::size_t BucketOf(std::int32_t column, std::int32_t row) const;

        std::vector<SteerNeighbour> _bodies;
        std::vector<std::uint32_t> _starts;  // of each bucket in _inCells, and one more
        std::vector<std::uint32_t> _inCells; // the bodies by bucket
        std::vector<std::array<std::int32_t, 2>> _cells;
        std::vector<std::uint32_t> _large; // wider than a cell: looked at by every search
        SteerPlane _plane = SteerPlane::Ground;
        float _cell = 1.0f;
        float _widest = 0.0f; // the largest radius of those in the cells
        std::array<std::int32_t, 4> _bounds{}; // the cells in use: the first and last column, the first and last row
    };

    /// Adds the entities of a store that have a Position and a Body. `plane`: the one the field is for.
    void AddBodies(const Entities &entities, SteerPlane plane, SteerField &field);

    /// `now` changed towards `wanted` by at most `most`
    [[nodiscard]] SteerPoint TowardsVelocity(const SteerPoint &now, const SteerPoint &wanted, float most);

    /// Adds SteerSystem, at SystemStage::Fixed and EntitySystem::kEngineOrder. AddBuiltInSystems does it.
    void AddSteerSystem(Entities &entities, SteerGuests guests = nullptr);
}

#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <math/Vector3.hpp>

#include "engine/base/Asset.hpp"

namespace N2Engine::Jobs
{
    class WorkerPool;
}

namespace N2Engine::AI
{
    /// Who walks on a mesh. It is baked for this size: a bigger agent on it would touch the walls.
    struct NavMeshSettings
    {
        float agentRadius = 0.5f;
        float agentHeight = 2.0f;
        float maxSlope = 45.0f; ///< degrees
        float maxStep = 0.4f;   ///< the highest edge it walks up
        /// The grid the ground is measured with; 0 is a third of the radius, or more for an agent that is tall for its radius.
        /// Half of it takes about four times as long.
        float cellSize = 0.0f;
        /// Pieces of ground smaller than this, in square units, are left out: table tops, ledges
        float minArea = 2.0f;

        /// cellSize, or what 0 stands for
        [[nodiscard]] float GetCellSize() const;
        /// What is wrong with it, or nothing
        [[nodiscard]] std::optional<std::string> Validate() const;
        bool operator==(const NavMeshSettings &) const = default;
    };

    enum class NavPathStatus
    {
        None,     ///< one of the two points is not near the mesh
        Partial,  ///< the goal cannot be reached: the path ends at the nearest place that can
        Complete, ///< the path ends at the goal
    };

    /// A tile of the mesh, as it is baked and saved. In cells of the grid (NavMesh.cpp).
    struct NavMeshTile;

    /**
     * The ground an agent of one size can walk on (issue #563, docs/navigation.html): convex polygons in square tiles, baked
     * from triangles with Recast and searched with Detour. An asset, saved as a .navmesh file.
     *
     * It never changes once made, and every const function may be called from any thread. The answers are the same on every
     * machine for the same file. Baking the same triangles is not promised to be: peers of a rollback or lockstep session
     * share a file.
     *
     * Without the module (N2ENGINE_USE_NAVIGATION) nothing can be baked or loaded, so there is no NavMesh.
     */
    class NavMesh final : public Base::Asset
    {
    public:
        static constexpr std::string_view ResourceTypeName = "NavMesh";
        static constexpr std::string_view Extension = ".navmesh";
        /// How far from the mesh a point may be to count as on it, unless the caller says otherwise
        static constexpr float kReach = 2.0f;

        NavMesh();
        ~NavMesh() override;

        /// Whether this build has the navigation module
        [[nodiscard]] static bool IsInBuild();

        /**
         * Bakes triangles (three indices each) whose front, seen counterclockwise, faces the walker. Tiles are baked on the
         * pool; the result does not depend on how many workers it has. An error when there is no ground to walk on, a number
         * is not finite, or the area is too large for the cell size.
         */
        [[nodiscard]] static std::expected<std::shared_ptr<NavMesh>, std::string>
        Bake(std::span<const Math::Vector3> vertices, std::span<const std::uint32_t> indices, const NavMeshSettings &settings,
             Jobs::WorkerPool &pool);

        /// The bytes of a .navmesh file, and back. The bytes may come from anywhere: all of them are checked.
        [[nodiscard]] std::vector<std::byte> ToBytes() const;
        [[nodiscard]] static std::expected<std::shared_ptr<NavMesh>, std::string> FromBytes(std::span<const std::byte> bytes);

        bool Load(const std::filesystem::path &path) override;
        [[nodiscard]] std::string GetResourceType() const override { return std::string(ResourceTypeName); }
        static void RegisterLoader();

        [[nodiscard]] const NavMeshSettings &GetSettings() const { return _settings; }
        [[nodiscard]] std::size_t GetTileCount() const;
        [[nodiscard]] std::size_t GetPolygonCount() const;
        /// The ground as triangles, three points each: to draw it
        [[nodiscard]] std::vector<Math::Vector3> GetTriangles() const;

        /// The point on the mesh nearest to `point`, if one is within `reach`
        [[nodiscard]] std::optional<Math::Vector3> NearestPoint(const Math::Vector3 &point, float reach = kReach) const;

        /**
         * The shortest way from one point to another, as the corners to walk to in turn, first the start and last the end.
         * Both are moved onto the mesh, at most `reach` away. `corners` is replaced.
         */
        NavPathStatus FindPath(const Math::Vector3 &from, const Math::Vector3 &to, std::vector<Math::Vector3> &corners,
                               float reach = kReach) const;

        /// Walks straight from `from` towards `to` and says where the edge of the mesh stops it; nothing when none does, or
        /// when `from` is not on the mesh
        [[nodiscard]] std::optional<Math::Vector3> Raycast(const Math::Vector3 &from, const Math::Vector3 &to,
                                                           float reach = kReach) const;

        /// Where a small step from `from` to `to` ends: it slides along the edges of the mesh and follows its height. Nothing
        /// when `from` is not on the mesh.
        [[nodiscard]] std::optional<Math::Vector3> Walk(const Math::Vector3 &from, const Math::Vector3 &to,
                                                        float reach = kReach) const;

        /// A point of the ground, every place as likely as any other. Three numbers from 0 to 1 decide which.
        [[nodiscard]] Math::Vector3 PointAt(float u, float v, float w) const;

    private:
        struct State;

        /// Makes the search structure from checked tiles
        [[nodiscard]] static std::expected<std::unique_ptr<State>, std::string> MakeState(std::vector<NavMeshTile> tiles,
                                                                                          const Math::Vector3 &origin,
                                                                                          const NavMeshSettings &settings);
        /// Becomes what `other` was, which is empty then
        void TakeFrom(NavMesh &other);

        NavMeshSettings _settings;
        std::unique_ptr<State> _state;
    };
}

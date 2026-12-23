// Triangles to walkable polygons, with Recast. Only in a build with the navigation module (engine/CMakeLists.txt).

#include "NavMeshTiles.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include <Recast.h>

#include "engine/jobs/WorkerPool.hpp"

namespace N2Engine::AI
{
    namespace
    {
        using Math::Vector3;

        template <auto Free>
        struct Freed
        {
            template <typename T>
            void operator()(T *made) const
            {
                Free(made);
            }
        };
        using Heightfield = std::unique_ptr<rcHeightfield, Freed<rcFreeHeightField>>;
        using CompactHeightfield = std::unique_ptr<rcCompactHeightfield, Freed<rcFreeCompactHeightfield>>;
        using ContourSet = std::unique_ptr<rcContourSet, Freed<rcFreeContourSet>>;
        using PolyMesh = std::unique_ptr<rcPolyMesh, Freed<rcFreePolyMesh>>;
        using PolyMeshDetail = std::unique_ptr<rcPolyMeshDetail, Freed<rcFreePolyMeshDetail>>;

        /// Cells a wall takes from the ground beside it, and what a tile sees of its neighbours so that their edges meet
        struct Grid
        {
            Vector3 origin;
            float cell = 0;
            float cellHeight = 0;
            int walkableHeight = 0;
            int walkableStep = 0;
            int walkableRadius = 0;
            int border = 0;

            [[nodiscard]] float TileSize() const { return static_cast<float>(kTileCells) * cell; }
        };

        /// The triangles of one tile, with those of its border
        struct Input
        {
            std::vector<float> vertices;
            std::vector<int> triangles;
            float low = std::numeric_limits<float>::max();
            float high = std::numeric_limits<float>::lowest();
        };

        std::expected<std::optional<NavMeshTile>, std::string> BakeTile(const Grid &grid, const NavMeshSettings &settings,
                                                                        const int tileX, const int tileZ, const Input &input)
        {
            const auto failed = [&](const char *const step)
            { return std::unexpected(std::format("tile {}, {}: {} failed (out of memory?)", tileX, tileZ, step)); };

            NavMeshTile tile;
            tile.x = tileX;
            tile.z = tileZ;
            // The same whole cells in every tile, or edges of two would not meet
            const double low = std::floor((static_cast<double>(input.low) - grid.origin.y) / grid.cellHeight) - 1;
            const double high = std::ceil((static_cast<double>(input.high) - grid.origin.y) / grid.cellHeight) + 1;
            if (high - low + grid.walkableHeight >= RC_SPAN_MAX_HEIGHT)
            {
                return std::unexpected(std::format("tile {}, {}: the ground there is {} high, and at this cell size at most {} "
                                                   "can be baked. A larger cell size allows more.",
                                                   tileX, tileZ, input.high - input.low, RC_SPAN_MAX_HEIGHT * grid.cellHeight));
            }
            tile.bottom = static_cast<std::int32_t>(low);
            tile.top = static_cast<std::int32_t>(high);

            const float around = static_cast<float>(grid.border) * grid.cell;
            const float minimum[3] = {grid.origin.x + static_cast<float>(tileX) * grid.TileSize() - around,
                                      grid.origin.y + static_cast<float>(tile.bottom) * grid.cellHeight,
                                      grid.origin.z + static_cast<float>(tileZ) * grid.TileSize() - around};
            const float maximum[3] = {minimum[0] + grid.TileSize() + 2 * around,
                                      grid.origin.y + static_cast<float>(tile.top) * grid.cellHeight,
                                      minimum[2] + grid.TileSize() + 2 * around};
            const int side = kTileCells + 2 * grid.border;

            rcContext context(false);
            const Heightfield solid(rcAllocHeightfield());
            if (!solid || !rcCreateHeightfield(&context, *solid, side, side, minimum, maximum, grid.cell, grid.cellHeight))
            {
                return failed("the height field");
            }
            const int vertexCount = static_cast<int>(input.vertices.size() / 3);
            const int triangleCount = static_cast<int>(input.triangles.size() / 3);
            std::vector<unsigned char> areas(static_cast<std::size_t>(triangleCount), RC_NULL_AREA);
            rcMarkWalkableTriangles(&context, settings.maxSlope, input.vertices.data(), vertexCount, input.triangles.data(),
                                    triangleCount, areas.data());
            if (!rcRasterizeTriangles(&context, input.vertices.data(), vertexCount, input.triangles.data(), areas.data(),
                                      triangleCount, *solid, grid.walkableStep))
            {
                return failed("measuring the ground");
            }
            rcFilterLowHangingWalkableObstacles(&context, grid.walkableStep, *solid);
            rcFilterLedgeSpans(&context, grid.walkableHeight, grid.walkableStep, *solid);
            rcFilterWalkableLowHeightSpans(&context, grid.walkableHeight, *solid);

            const CompactHeightfield compact(rcAllocCompactHeightfield());
            if (!compact || !rcBuildCompactHeightfield(&context, grid.walkableHeight, grid.walkableStep, *solid, *compact))
            {
                return failed("the open space");
            }
            if (grid.walkableRadius > 0 && !rcErodeWalkableArea(&context, grid.walkableRadius, *compact))
            {
                return failed("keeping off the walls");
            }
            const float cellArea = grid.cell * grid.cell;
            const int smallest = static_cast<int>(std::min(settings.minArea / cellArea, 1.0e6f));
            if (!rcBuildDistanceField(&context, *compact) ||
                !rcBuildRegions(&context, *compact, grid.border, smallest, 20 * 20))
            {
                return failed("dividing the ground");
            }
            const ContourSet contours(rcAllocContourSet());
            constexpr float kEdgeError = 1.3f; // cells
            const int longestEdge = static_cast<int>(12.0f / grid.cell);
            if (!contours || !rcBuildContours(&context, *compact, kEdgeError, longestEdge, *contours))
            {
                return failed("the outlines");
            }
            if (contours->nconts == 0)
            {
                return std::nullopt;
            }
            const PolyMesh mesh(rcAllocPolyMesh());
            if (!mesh || !rcBuildPolyMesh(&context, *contours, kPolygonCorners, *mesh))
            {
                return failed("the polygons");
            }
            const PolyMeshDetail detail(rcAllocPolyMeshDetail());
            if (!detail || !rcBuildPolyMeshDetail(&context, *mesh, *compact, 6 * grid.cell, grid.cellHeight, *detail))
            {
                return failed("the surface of the polygons");
            }
            if (mesh->npolys == 0)
            {
                return std::nullopt;
            }

            tile.vertices.assign(mesh->verts, mesh->verts + mesh->nverts * 3);
            tile.polygons.assign(mesh->polys, mesh->polys + mesh->npolys * 2 * kPolygonCorners);
            tile.details.resize(static_cast<std::size_t>(detail->nmeshes));
            for (int i = 0; i < detail->nmeshes; ++i)
            {
                std::copy_n(detail->meshes + i * 4, 4, tile.details[static_cast<std::size_t>(i)].begin());
            }
            tile.detailVertices.reserve(static_cast<std::size_t>(detail->nverts));
            for (int i = 0; i < detail->nverts; ++i)
            {
                const float *const at = detail->verts + i * 3;
                tile.detailVertices.emplace_back(at[0], at[1], at[2]);
            }
            tile.detailTriangles.resize(static_cast<std::size_t>(detail->ntris));
            for (int i = 0; i < detail->ntris; ++i)
            {
                std::copy_n(detail->tris + i * 4, 4, tile.detailTriangles[static_cast<std::size_t>(i)].begin());
            }
            return tile;
        }
    }

    std::expected<BakedTiles, std::string> BakeTiles(const std::span<const Vector3> vertices,
                                                     const std::span<const std::uint32_t> indices,
                                                     const NavMeshSettings &settings, Jobs::WorkerPool &pool)
    {
        if (const auto wrong = settings.Validate())
        {
            return std::unexpected(*wrong);
        }
        if (indices.empty() || indices.size() % 3 != 0)
        {
            return std::unexpected(std::string("there are no triangles to bake"));
        }
        Vector3 low(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
        Vector3 high(-low.x, -low.y, -low.z);
        for (const std::uint32_t index : indices)
        {
            if (index >= vertices.size())
            {
                return std::unexpected(std::string("a triangle names a vertex that does not exist"));
            }
            const Vector3 &at = vertices[index];
            if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z))
            {
                return std::unexpected(std::string("a vertex is not a finite number"));
            }
            low = Vector3(std::min(low.x, at.x), std::min(low.y, at.y), std::min(low.z, at.z));
            high = Vector3(std::max(high.x, at.x), std::max(high.y, at.y), std::max(high.z, at.z));
        }

        constexpr float kFarOut = 1.0e7f;
        if (std::max({-low.x, -low.y, -low.z, high.x, high.y, high.z}) > kFarOut)
        {
            return std::unexpected(std::string("the ground is more than 10,000,000 units from the origin"));
        }

        Grid grid;
        grid.cell = settings.GetCellSize();
        grid.cellHeight = grid.cell * kCellHeightRatio;
        grid.walkableHeight = std::max(3, static_cast<int>(std::ceil(settings.agentHeight / grid.cellHeight)));
        grid.walkableStep = static_cast<int>(std::floor(settings.maxStep / grid.cellHeight));
        grid.walkableRadius = static_cast<int>(std::ceil(settings.agentRadius / grid.cell));
        grid.border = grid.walkableRadius + 3;
        grid.origin = low;

        const double tilesX = std::floor((static_cast<double>(high.x) - low.x) / grid.TileSize()) + 1;
        const double tilesZ = std::floor((static_cast<double>(high.z) - low.z) / grid.TileSize()) + 1;
        if (tilesX * tilesZ > static_cast<double>(kMaxTiles))
        {
            return std::unexpected(std::format("the ground is {:.0f} by {:.0f}, too large for a cell size of {}", high.x - low.x,
                                               high.z - low.z, grid.cell));
        }
        const int across = static_cast<int>(tilesX);
        const int along = static_cast<int>(tilesZ);

        // Which triangles each tile sees, in their order
        std::vector<std::vector<std::uint32_t>> seen(static_cast<std::size_t>(across) * static_cast<std::size_t>(along));
        const float around = static_cast<float>(grid.border + 1) * grid.cell;
        const auto tileOf = [&](const float at, const float from, const int count)
        { return std::clamp(static_cast<int>(std::floor((at - from) / grid.TileSize())), 0, count - 1); };
        for (std::size_t i = 0; i < indices.size(); i += 3)
        {
            const Vector3 &a = vertices[indices[i]];
            const Vector3 &b = vertices[indices[i + 1]];
            const Vector3 &c = vertices[indices[i + 2]];
            const int x0 = tileOf(std::min({a.x, b.x, c.x}) - around, low.x, across);
            const int x1 = tileOf(std::max({a.x, b.x, c.x}) + around, low.x, across);
            const int z0 = tileOf(std::min({a.z, b.z, c.z}) - around, low.z, along);
            const int z1 = tileOf(std::max({a.z, b.z, c.z}) + around, low.z, along);
            for (int z = z0; z <= z1; ++z)
            {
                for (int x = x0; x <= x1; ++x)
                {
                    seen[static_cast<std::size_t>(z) * static_cast<std::size_t>(across) + static_cast<std::size_t>(x)].push_back(
                        static_cast<std::uint32_t>(i));
                }
            }
        }

        std::vector<std::expected<std::optional<NavMeshTile>, std::string>> results(seen.size());
        pool.ParallelFor(seen.size(), 1,
                         [&](const Jobs::JobRange &range)
                         {
                             for (std::size_t t = range.begin; t < range.end; ++t)
                             {
                                 if (seen[t].empty())
                                 {
                                     continue;
                                 }
                                 Input input;
                                 input.vertices.reserve(seen[t].size() * 9);
                                 for (const std::uint32_t first : seen[t])
                                 {
                                     for (std::uint32_t corner = 0; corner < 3; ++corner)
                                     {
                                         const Vector3 &at = vertices[indices[first + corner]];
                                         input.triangles.push_back(static_cast<int>(input.vertices.size() / 3));
                                         input.vertices.insert(input.vertices.end(), {at.x, at.y, at.z});
                                         input.low = std::min(input.low, at.y);
                                         input.high = std::max(input.high, at.y);
                                     }
                                 }
                                 results[t] = BakeTile(grid, settings, static_cast<int>(t % static_cast<std::size_t>(across)),
                                                       static_cast<int>(t / static_cast<std::size_t>(across)), input);
                             }
                         });

        BakedTiles baked;
        baked.origin = grid.origin;
        for (auto &result : results)
        {
            if (!result)
            {
                return std::unexpected(std::move(result.error()));
            }
            if (*result)
            {
                baked.tiles.push_back(std::move(**result));
            }
        }
        if (baked.tiles.empty())
        {
            return std::unexpected(std::string("nothing there can be walked on: check the slope, the size of the agent, and "
                                               "that the ground faces up"));
        }
        return baked;
    }
}

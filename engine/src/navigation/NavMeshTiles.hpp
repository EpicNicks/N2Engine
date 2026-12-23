#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include <math/Vector3.hpp>

#include "engine/navigation/NavMesh.hpp"

namespace N2Engine::Jobs
{
    class WorkerPool;
}

/// What the baking (NavMeshBake.cpp) hands to the mesh (NavMesh.cpp): Recast's polygons, in cells
namespace N2Engine::AI
{
    /// Cells along a tile's side
    inline constexpr int kTileCells = 128;
    /// Cells are half as high as they are wide
    inline constexpr float kCellHeightRatio = 0.5f;
    /// An agent's height and step together, and its radius, in cells at most. Recast keeps the room above a cell and twice the
    /// distance to a wall in a byte each: with more, no cell would join the next, or walls would be kept off by too little.
    inline constexpr float kMostCellsUp = 250.0f;
    inline constexpr float kMostCellsAside = 125.0f;
    /// Corners of a polygon at most
    inline constexpr int kPolygonCorners = 6;
    /// A corner a polygon does not have; its neighbour across an edge without one
    inline constexpr std::uint16_t kNoIndex = 0xFFFF;
    /// Tiles of a mesh at most
    inline constexpr std::size_t kMaxTiles = 65'536;

    struct NavMeshTile
    {
        /// Which tile, from the origin
        std::int32_t x = 0;
        std::int32_t z = 0;
        /// The lowest and the highest cell, from the origin
        std::int32_t bottom = 0;
        std::int32_t top = 0;
        /// Three a corner: cells from the tile's lowest corner
        std::vector<std::uint16_t> vertices;
        /// kPolygonCorners corners each, then what is across each edge: a polygon, or 0x8000 with a side of the tile
        std::vector<std::uint16_t> polygons;
        /// The surface in each polygon: first vertex, vertices (the polygon's corners first), first triangle, triangles
        std::vector<std::array<std::uint32_t, 4>> details;
        std::vector<Math::Vector3> detailVertices;
        /// Three vertices of the detail, and Recast's edge flags
        std::vector<std::array<std::uint8_t, 4>> detailTriangles;

        [[nodiscard]] std::size_t PolygonCount() const { return polygons.size() / (2 * kPolygonCorners); }
    };

    struct BakedTiles
    {
        Math::Vector3 origin;
        std::vector<NavMeshTile> tiles;
    };

    [[nodiscard]] std::expected<BakedTiles, std::string> BakeTiles(std::span<const Math::Vector3> vertices,
                                                                   std::span<const std::uint32_t> indices,
                                                                   const NavMeshSettings &settings, Jobs::WorkerPool &pool);
}

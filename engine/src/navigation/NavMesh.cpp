#include "engine/navigation/NavMesh.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <mutex>
#include <new>
#include <set>
#include <utility>

#include "NavMeshTiles.hpp"
#include "engine/jobs/WorkerPool.hpp"

#if N2ENGINE_NAVIGATION_ENABLED
#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#endif

namespace N2Engine::AI
{
    using Math::Vector3;

    float NavMeshSettings::GetCellSize() const
    {
        // (as high as the agent and its step need, or it could not be baked)
        return cellSize > 0 ? cellSize
                            : std::max({agentRadius / 3.0f, 0.05f, (agentHeight + maxStep) / (kCellHeightRatio * kMostCellsUp)});
    }

    std::optional<std::string> NavMeshSettings::Validate() const
    {
        const auto within = [](const float value, const float low, const float high) { return value >= low && value <= high; };
        if (!within(agentRadius, 0.0f, 100.0f))
        {
            return "the agent's radius must be from 0 to 100";
        }
        if (!within(agentHeight, 0.01f, 1000.0f))
        {
            return "the agent's height must be from 0.01 to 1000";
        }
        if (!within(maxSlope, 0.0f, 85.0f))
        {
            return "the slope must be from 0 to 85 degrees";
        }
        if (!within(maxStep, 0.0f, 100.0f))
        {
            return "the step must be from 0 to 100";
        }
        if (cellSize != 0.0f && !within(cellSize, 0.01f, 100.0f))
        {
            return "the cell size must be 0, or from 0.01 to 100";
        }
        if (!within(minArea, 0.0f, 1.0e6f))
        {
            return "the smallest area must be from 0 to 1,000,000";
        }
        const float cell = GetCellSize();
        const float least = std::max((agentHeight + maxStep) / (kCellHeightRatio * kMostCellsUp), agentRadius / kMostCellsAside);
        if (cell < least)
        {
            return std::format("the cell size {} is too small for an agent of this size: it must be {:.3f} or more, or 0", cell,
                               std::ceil(least * 1000.0f) / 1000.0f);
        }
        return std::nullopt;
    }

#if N2ENGINE_NAVIGATION_ENABLED

    namespace
    {
        // == The file: magic, version, settings, origin, tiles, and a hash of all before it; little-endian ==
        constexpr std::array<std::uint8_t, 4> kMagic{'N', '2', 'N', 'M'};
        constexpr std::uint32_t kFileVersion = 1;

        std::uint64_t Hash(const std::span<const std::byte> bytes)
        {
            std::uint64_t hash = 0xcbf29ce484222325ull;
            for (const std::byte byte : bytes)
            {
                hash = (hash ^ std::to_integer<std::uint64_t>(byte)) * 0x100000001b3ull;
            }
            return hash;
        }

        class Writer
        {
        public:
            template <typename T>
            void Whole(const T value)
            {
                for (std::size_t i = 0; i < sizeof(T); ++i)
                {
                    bytes.push_back(static_cast<std::byte>(static_cast<std::uint64_t>(value) >> (8 * i)));
                }
            }
            void Float(const float value) { Whole(std::bit_cast<std::uint32_t>(value)); }
            void Point(const Vector3 &at)
            {
                Float(at.x);
                Float(at.y);
                Float(at.z);
            }

            std::vector<std::byte> bytes;
        };

        class Reader
        {
        public:
            explicit Reader(const std::span<const std::byte> bytes) : _left(bytes) {}

            template <typename T>
            T Whole()
            {
                if (_left.size() < sizeof(T))
                {
                    good = false;
                    _left = {};
                    return T{};
                }
                std::uint64_t value = 0;
                for (std::size_t i = 0; i < sizeof(T); ++i)
                {
                    value |= std::to_integer<std::uint64_t>(_left[i]) << (8 * i);
                }
                _left = _left.subspan(sizeof(T));
                return static_cast<T>(value);
            }
            float Float()
            {
                const float value = std::bit_cast<float>(Whole<std::uint32_t>());
                good = good && std::isfinite(value);
                return value;
            }
            Vector3 Point()
            {
                const float x = Float();
                const float y = Float();
                const float z = Float();
                return {x, y, z};
            }
            /// A count of things of that many bytes each, all of which are still there
            std::size_t Count(const std::size_t size, const std::size_t most)
            {
                const std::size_t count = Whole<std::uint32_t>();
                if (count > most || count > _left.size() / size)
                {
                    good = false;
                    return 0;
                }
                return count;
            }
            [[nodiscard]] bool Done() const { return good && _left.empty(); }

            bool good = true;

        private:
            std::span<const std::byte> _left;
        };

        /// Whether Detour can make a tile of it and search that without looking outside of what is there. It trusts all of this.
        bool IsSound(const NavMeshTile &tile, const Vector3 &origin, const float cell)
        {
            const std::size_t corners = tile.vertices.size() / 3;
            const std::size_t polygons = tile.PolygonCount();
            if (corners < 3 || corners >= kNoIndex || polygons == 0 || polygons >= 0x8000 || tile.details.size() != polygons ||
                tile.top < tile.bottom)
            {
                return false;
            }
            // The surface lies in the tile, give or take a little
            const float side = static_cast<float>(kTileCells) * cell;
            const float slack = 8 * cell;
            const Vector3 low(origin.x + static_cast<float>(tile.x) * side - slack,
                              origin.y + static_cast<float>(tile.bottom) * cell * kCellHeightRatio - slack,
                              origin.z + static_cast<float>(tile.z) * side - slack);
            const Vector3 high(low.x + side + 2 * slack,
                               origin.y + static_cast<float>(tile.top) * cell * kCellHeightRatio + slack,
                               low.z + side + 2 * slack);
            if (!std::ranges::all_of(tile.detailVertices,
                                     [&](const Vector3 &at)
                                     {
                                         return at.x >= low.x && at.x <= high.x && at.y >= low.y && at.y <= high.y &&
                                                at.z >= low.z && at.z <= high.z;
                                     }))
            {
                return false;
            }
            std::size_t extraVertices = 0;
            for (std::size_t i = 0; i < polygons; ++i)
            {
                const std::uint16_t *const polygon = tile.polygons.data() + i * 2 * kPolygonCorners;
                std::size_t count = 0;
                while (count < static_cast<std::size_t>(kPolygonCorners) && polygon[count] != kNoIndex)
                {
                    if (polygon[count] >= corners)
                    {
                        return false;
                    }
                    ++count;
                }
                if (count < 3)
                {
                    return false;
                }
                for (std::size_t edge = 0; edge < static_cast<std::size_t>(kPolygonCorners); ++edge)
                {
                    if (edge >= count && polygon[edge] != kNoIndex)
                    {
                        return false;
                    }
                    const std::uint16_t across = polygon[kPolygonCorners + edge];
                    // Another polygon, a side of the tile (0x8000 and 0 to 3, or 15 for none), or nothing
                    const bool fine = across == kNoIndex || ((across & 0x8000) != 0 ? ((across & 0xF) <= 3 || (across & 0xF) == 0xF)
                                                                                     : across < polygons);
                    if (!fine)
                    {
                        return false;
                    }
                }
                const auto &[firstVertex, vertices, firstTriangle, triangles] = tile.details[i];
                if (vertices < count || vertices > 255 || triangles == 0 || triangles > 255 ||
                    firstVertex > tile.detailVertices.size() || vertices > tile.detailVertices.size() - firstVertex ||
                    firstTriangle > tile.detailTriangles.size() || triangles > tile.detailTriangles.size() - firstTriangle)
                {
                    return false;
                }
                extraVertices += vertices - count;
                bool edge = false; // Detour takes it that a polygon has one, which its triangles mark
                for (std::uint32_t t = 0; t < triangles; ++t)
                {
                    const auto &triangle = tile.detailTriangles[firstTriangle + t];
                    edge = edge || (triangle[3] & 0b010101) != 0;
                    if (triangle[0] >= vertices || triangle[1] >= vertices || triangle[2] >= vertices)
                    {
                        return false;
                    }
                }
                if (!edge)
                {
                    return false;
                }
            }
            return extraVertices <= 0xFFFF; // what Detour can number
        }

        /// A search takes at most this many polygons into account; a longer way comes out partial
        constexpr int kSearchNodes = 16'384;
        constexpr int kLongestPath = 4'096;

        struct NavMeshFreed
        {
            void operator()(dtNavMesh *mesh) const { dtFreeNavMesh(mesh); }
        };

        /// Detour's search has working memory of its own, so each thread that asks takes one
        struct Search
        {
            Search() : query(dtAllocNavMeshQuery()) {}
            Search(const Search &) = delete;
            Search &operator=(const Search &) = delete;
            ~Search() { dtFreeNavMeshQuery(query); }

            dtNavMeshQuery *query;
            std::vector<dtPolyRef> polygons = std::vector<dtPolyRef>(kLongestPath);
            std::vector<dtPolyRef> straightPolygons = std::vector<dtPolyRef>(kLongestPath);
            std::vector<unsigned char> flags = std::vector<unsigned char>(kLongestPath);
            std::vector<float> points = std::vector<float>(kLongestPath * 3);
        };

        struct OnMesh
        {
            dtPolyRef polygon = 0;
            float at[3]{};
        };

        const dtQueryFilter kEverything;

        /// Where a ray along the ground meets the edge of the mesh, as a part of its length, and the polygon it is in there.
        /// dtNavMeshQuery::raycast, but it always ends: in a damaged file polygons may lead in a circle, which that one
        /// follows for ever.
        std::optional<std::pair<dtPolyRef, float>> EdgeOnRay(const dtNavMesh &mesh, const OnMesh &start, const float *const end)
        {
            dtPolyRef polygon = start.polygon;
            float furthest = 0;
            for (int step = 0; step < kLongestPath; ++step)
            {
                const dtMeshTile *tile = nullptr;
                const dtPoly *shape = nullptr;
                mesh.getTileAndPolyByRefUnsafe(polygon, &tile, &shape);
                float corners[DT_VERTS_PER_POLYGON * 3];
                for (int i = 0; i < shape->vertCount; ++i)
                {
                    dtVcopy(corners + i * 3, tile->verts + shape->verts[i] * 3);
                }
                float in = 0;
                float out = 0;
                int edgeIn = -1;
                int edgeOut = -1;
                if (!dtIntersectSegmentPoly2D(start.at, end, corners, shape->vertCount, in, out, edgeIn, edgeOut))
                {
                    break;
                }
                furthest = std::max(furthest, out);
                if (edgeOut < 0)
                {
                    return std::nullopt; // it ends in this polygon
                }
                dtPolyRef next = 0;
                for (unsigned int i = shape->firstLink; i != DT_NULL_LINK && next == 0; i = tile->links[i].next)
                {
                    const dtLink &link = tile->links[i];
                    if (link.edge != edgeOut)
                    {
                        continue;
                    }
                    // Across the side of a tile the neighbour may have only a part of the edge, in 255ths
                    const int axis = link.side == 0 || link.side == 4 ? 2 : 0;
                    const float left = corners[edgeOut * 3 + axis];
                    const float right = corners[(edgeOut + 1) % shape->vertCount * 3 + axis];
                    const float a = left + (right - left) * (static_cast<float>(link.bmin) / 255.0f);
                    const float b = left + (right - left) * (static_cast<float>(link.bmax) / 255.0f);
                    const float at = start.at[axis] + (end[axis] - start.at[axis]) * out;
                    if (link.side == 0xff || (link.bmin == 0 && link.bmax == 255) ||
                        (at >= std::min(a, b) && at <= std::max(a, b)))
                    {
                        next = link.ref;
                    }
                }
                if (next == 0)
                {
                    break;
                }
                polygon = next;
            }
            return std::pair(polygon, furthest);
        }
    }

    struct NavMesh::State
    {
        Vector3 origin;
        std::vector<NavMeshTile> tiles;
        std::unique_ptr<dtNavMesh, NavMeshFreed> mesh;

        std::mutex mutex;
        std::vector<std::unique_ptr<Search>> idle;

        /// One search, for as long as this lives
        class Lease
        {
        public:
            explicit Lease(State &state) : _state(state)
            {
                {
                    const std::scoped_lock lock(state.mutex);
                    if (!state.idle.empty())
                    {
                        _search = std::move(state.idle.back());
                        state.idle.pop_back();
                    }
                }
                if (!_search)
                {
                    _search = std::make_unique<Search>();
                    if (_search->query == nullptr || dtStatusFailed(_search->query->init(state.mesh.get(), kSearchNodes)))
                    {
                        throw std::bad_alloc();
                    }
                }
            }
            Lease(const Lease &) = delete;
            Lease &operator=(const Lease &) = delete;
            ~Lease()
            {
                const std::scoped_lock lock(_state.mutex);
                _state.idle.push_back(std::move(_search));
            }

            Search *operator->() const { return _search.get(); }

            [[nodiscard]] std::optional<OnMesh> Nearest(const Vector3 &point, const float reach) const
            {
                if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) || !(reach >= 0))
                {
                    return std::nullopt;
                }
                const float from[3] = {point.x, point.y, point.z};
                const float around[3] = {reach, reach, reach};
                OnMesh found;
                if (dtStatusFailed(_search->query->findNearestPoly(from, around, &kEverything, &found.polygon, found.at)) ||
                    found.polygon == 0 || dtVdistSqr(from, found.at) > reach * reach)
                {
                    return std::nullopt;
                }
                return found;
            }

            /// The surface at a place of the polygon, or the height the place has when Detour finds none
            [[nodiscard]] Vector3 OnSurface(const dtPolyRef polygon, const float *const at) const
            {
                float height = at[1];
                (void)_search->query->getPolyHeight(polygon, at, &height);
                return {at[0], height, at[2]};
            }

        private:
            State &_state;
            std::unique_ptr<Search> _search;
        };
    };

    bool NavMesh::IsInBuild() { return true; }

    std::expected<std::unique_ptr<NavMesh::State>, std::string> NavMesh::MakeState(std::vector<NavMeshTile> tiles,
                                                                                  const Vector3 &origin,
                                                                                  const NavMeshSettings &settings)
    {
        const float cell = settings.GetCellSize();
        const float cellHeight = cell * kCellHeightRatio;
        const float tileSize = static_cast<float>(kTileCells) * cell;

        auto state = std::make_unique<State>();
        state->origin = origin;
        state->mesh.reset(dtAllocNavMesh());
        dtNavMeshParams whole{};
        whole.orig[0] = origin.x;
        whole.orig[1] = origin.y;
        whole.orig[2] = origin.z;
        whole.tileWidth = tileSize;
        whole.tileHeight = tileSize;
        whole.maxTiles = static_cast<int>(tiles.size());
        for (const NavMeshTile &tile : tiles)
        {
            whole.maxPolys = std::max(whole.maxPolys, static_cast<int>(tile.PolygonCount()));
        }
        if (!state->mesh || dtStatusFailed(state->mesh->init(&whole)))
        {
            return std::unexpected(std::string("out of memory"));
        }
        for (const NavMeshTile &tile : tiles)
        {
            const std::vector<unsigned short> flags(tile.PolygonCount(), 1);
            const std::vector<unsigned char> areas(tile.PolygonCount(), 0);
            dtNavMeshCreateParams with{};
            with.verts = tile.vertices.data();
            with.vertCount = static_cast<int>(tile.vertices.size() / 3);
            with.polys = tile.polygons.data();
            with.polyFlags = flags.data();
            with.polyAreas = areas.data();
            with.polyCount = static_cast<int>(tile.PolygonCount());
            with.nvp = kPolygonCorners;
            with.detailMeshes = tile.details.front().data();
            std::vector<float> packed; // three floats a vertex, whatever Vector3 is
            packed.reserve(tile.detailVertices.size() * 3);
            for (const Vector3 &at : tile.detailVertices)
            {
                packed.insert(packed.end(), {at.x, at.y, at.z});
            }
            with.detailVerts = packed.data();
            with.detailVertsCount = static_cast<int>(tile.detailVertices.size());
            with.detailTris = tile.detailTriangles.front().data();
            with.detailTriCount = static_cast<int>(tile.detailTriangles.size());
            with.tileX = tile.x;
            with.tileY = tile.z;
            with.bmin[0] = origin.x + static_cast<float>(tile.x) * tileSize;
            with.bmin[1] = origin.y + static_cast<float>(tile.bottom) * cellHeight;
            with.bmin[2] = origin.z + static_cast<float>(tile.z) * tileSize;
            with.bmax[0] = with.bmin[0] + tileSize;
            with.bmax[1] = origin.y + static_cast<float>(tile.top) * cellHeight;
            with.bmax[2] = with.bmin[2] + tileSize;
            with.walkableHeight = settings.agentHeight;
            with.walkableRadius = settings.agentRadius;
            with.walkableClimb = settings.maxStep;
            with.cs = cell;
            with.ch = cellHeight;
            with.buildBvTree = true;
            unsigned char *data = nullptr;
            int size = 0;
            if (!dtCreateNavMeshData(&with, &data, &size))
            {
                return std::unexpected(std::format("tile {}, {} could not be made", tile.x, tile.z));
            }
            if (dtStatusFailed(state->mesh->addTile(data, size, DT_TILE_FREE_DATA, 0, nullptr)))
            {
                dtFree(data);
                return std::unexpected(std::format("tile {}, {} could not be added", tile.x, tile.z));
            }
        }
        state->tiles = std::move(tiles);
        return state;
    }

    std::expected<std::shared_ptr<NavMesh>, std::string> NavMesh::Bake(const std::span<const Vector3> vertices,
                                                                      const std::span<const std::uint32_t> indices,
                                                                      const NavMeshSettings &settings, Jobs::WorkerPool &pool)
    {
        auto baked = BakeTiles(vertices, indices, settings, pool);
        if (!baked)
        {
            return std::unexpected(std::move(baked.error()));
        }
        if (!std::ranges::all_of(baked->tiles, [&](const NavMeshTile &tile)
                                 { return IsSound(tile, baked->origin, settings.GetCellSize()); }))
        {
            return std::unexpected(std::string("the ground is too fine for the cell size: a larger one may do"));
        }
        auto state = MakeState(std::move(baked->tiles), baked->origin, settings);
        if (!state)
        {
            return std::unexpected(std::move(state.error()));
        }
        auto mesh = std::make_shared<NavMesh>();
        mesh->_settings = settings;
        mesh->_state = std::move(*state);
        return mesh;
    }

    std::vector<std::byte> NavMesh::ToBytes() const
    {
        Writer out;
        if (!_state)
        {
            return {};
        }
        for (const std::uint8_t letter : kMagic)
        {
            out.Whole(letter);
        }
        out.Whole(kFileVersion);
        for (const float value : {_settings.agentRadius, _settings.agentHeight, _settings.maxSlope, _settings.maxStep,
                                  _settings.cellSize, _settings.minArea})
        {
            out.Float(value);
        }
        out.Point(_state->origin);
        out.Whole(static_cast<std::uint32_t>(_state->tiles.size()));
        for (const NavMeshTile &tile : _state->tiles)
        {
            for (const std::int32_t value : {tile.x, tile.z, tile.bottom, tile.top})
            {
                out.Whole(static_cast<std::uint32_t>(value));
            }
            out.Whole(static_cast<std::uint32_t>(tile.vertices.size() / 3));
            for (const std::uint16_t value : tile.vertices)
            {
                out.Whole(value);
            }
            out.Whole(static_cast<std::uint32_t>(tile.PolygonCount()));
            for (const std::uint16_t value : tile.polygons)
            {
                out.Whole(value);
            }
            for (const auto &detail : tile.details)
            {
                for (const std::uint32_t value : detail)
                {
                    out.Whole(value);
                }
            }
            out.Whole(static_cast<std::uint32_t>(tile.detailVertices.size()));
            for (const Vector3 &at : tile.detailVertices)
            {
                out.Point(at);
            }
            out.Whole(static_cast<std::uint32_t>(tile.detailTriangles.size()));
            for (const auto &triangle : tile.detailTriangles)
            {
                for (const std::uint8_t value : triangle)
                {
                    out.Whole(value);
                }
            }
        }
        out.Whole(Hash(out.bytes));
        return std::move(out.bytes);
    }

    std::expected<std::shared_ptr<NavMesh>, std::string> NavMesh::FromBytes(const std::span<const std::byte> bytes)
    {
        const auto damaged = [] { return std::unexpected(std::string("the file is damaged, or is no navigation mesh")); };
        if (bytes.size() < kMagic.size() + sizeof(kFileVersion) + sizeof(std::uint64_t) ||
            std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0)
        {
            return damaged();
        }
        Reader in(bytes.subspan(kMagic.size(), bytes.size() - kMagic.size() - sizeof(std::uint64_t)));
        if (const auto version = in.Whole<std::uint32_t>(); version != kFileVersion)
        {
            return std::unexpected(std::format("the file has version {}, and this engine reads {}: bake it again", version,
                                               kFileVersion));
        }
        if (Reader(bytes.last(sizeof(std::uint64_t))).Whole<std::uint64_t>() != Hash(bytes.first(bytes.size() - sizeof(std::uint64_t))))
        {
            return damaged();
        }

        NavMeshSettings settings;
        for (float *const value : {&settings.agentRadius, &settings.agentHeight, &settings.maxSlope, &settings.maxStep,
                                   &settings.cellSize, &settings.minArea})
        {
            *value = in.Float();
        }
        const Vector3 origin = in.Point();
        const std::size_t count = in.Count(16, kMaxTiles);
        constexpr float kFarOut = 1.0e7f;
        if (!in.good || settings.Validate() || count == 0 || std::abs(origin.x) > kFarOut || std::abs(origin.y) > kFarOut ||
            std::abs(origin.z) > kFarOut)
        {
            return damaged();
        }
        std::vector<NavMeshTile> tiles(count);
        std::set<std::pair<std::int32_t, std::int32_t>> places;
        for (NavMeshTile &tile : tiles)
        {
            for (std::int32_t *const value : {&tile.x, &tile.z, &tile.bottom, &tile.top})
            {
                *value = static_cast<std::int32_t>(in.Whole<std::uint32_t>());
            }
            tile.vertices.resize(in.Count(6, kNoIndex) * 3);
            for (std::uint16_t &value : tile.vertices)
            {
                value = in.Whole<std::uint16_t>();
            }
            const std::size_t polygons = in.Count(4 * kPolygonCorners + 16, 0x8000);
            tile.polygons.resize(polygons * 2 * kPolygonCorners);
            for (std::uint16_t &value : tile.polygons)
            {
                value = in.Whole<std::uint16_t>();
            }
            tile.details.resize(polygons);
            for (auto &detail : tile.details)
            {
                for (std::uint32_t &value : detail)
                {
                    value = in.Whole<std::uint32_t>();
                }
            }
            tile.detailVertices.resize(in.Count(12, 0x8000 * 255));
            for (Vector3 &at : tile.detailVertices)
            {
                at = in.Point();
            }
            tile.detailTriangles.resize(in.Count(4, 0x8000 * 255));
            for (auto &triangle : tile.detailTriangles)
            {
                for (std::uint8_t &value : triangle)
                {
                    value = in.Whole<std::uint8_t>();
                }
            }
            constexpr std::int32_t kFarthest = 65'536;
            if (!in.good || tile.x < 0 || tile.x > kFarthest || tile.z < 0 || tile.z > kFarthest ||
                tile.bottom < -kFarthest || tile.top > kFarthest || !places.emplace(tile.x, tile.z).second ||
                !IsSound(tile, origin, settings.GetCellSize()))
            {
                return damaged();
            }
        }
        if (!in.Done())
        {
            return damaged();
        }
        auto state = MakeState(std::move(tiles), origin, settings);
        if (!state)
        {
            return std::unexpected(std::move(state.error()));
        }
        auto mesh = std::make_shared<NavMesh>();
        mesh->_settings = settings;
        mesh->_state = std::move(*state);
        return mesh;
    }

    std::size_t NavMesh::GetTileCount() const { return _state ? _state->tiles.size() : 0; }

    std::size_t NavMesh::GetPolygonCount() const
    {
        std::size_t count = 0;
        if (_state)
        {
            for (const NavMeshTile &tile : _state->tiles)
            {
                count += tile.PolygonCount();
            }
        }
        return count;
    }

    std::vector<Vector3> NavMesh::GetTriangles() const
    {
        std::vector<Vector3> triangles;
        if (!_state)
        {
            return triangles;
        }
        for (const NavMeshTile &tile : _state->tiles)
        {
            triangles.reserve(triangles.size() + tile.detailTriangles.size() * 3);
            for (const auto &[firstVertex, vertices, firstTriangle, count] : tile.details)
            {
                for (std::uint32_t t = 0; t < count; ++t)
                {
                    const auto &triangle = tile.detailTriangles[firstTriangle + t];
                    for (int corner = 0; corner < 3; ++corner)
                    {
                        triangles.push_back(tile.detailVertices[firstVertex + triangle[static_cast<std::size_t>(corner)]]);
                    }
                }
            }
        }
        return triangles;
    }

    std::optional<Vector3> NavMesh::NearestPoint(const Vector3 &point, const float reach) const
    {
        if (!_state)
        {
            return std::nullopt;
        }
        const State::Lease search(*_state);
        const auto found = search.Nearest(point, reach);
        return found ? std::optional(Vector3(found->at[0], found->at[1], found->at[2])) : std::nullopt;
    }

    NavPathStatus NavMesh::FindPath(const Vector3 &from, const Vector3 &to, std::vector<Vector3> &corners,
                                    const float reach) const
    {
        corners.clear();
        if (!_state)
        {
            return NavPathStatus::None;
        }
        const State::Lease search(*_state);
        const auto start = search.Nearest(from, reach);
        auto end = search.Nearest(to, reach);
        if (!start || !end)
        {
            return NavPathStatus::None;
        }
        int count = 0;
        if (dtStatusFailed(search->query->findPath(start->polygon, end->polygon, start->at, end->at, &kEverything,
                                                   search->polygons.data(), &count, kLongestPath)) ||
            count == 0)
        {
            return NavPathStatus::None;
        }
        const dtPolyRef last = search->polygons[static_cast<std::size_t>(count - 1)];
        const bool complete = last == end->polygon;
        if (!complete)
        {
            float nearest[3];
            (void)search->query->closestPointOnPoly(last, end->at, nearest, nullptr);
            dtVcopy(end->at, nearest);
        }
        int points = 0;
        if (dtStatusFailed(search->query->findStraightPath(start->at, end->at, search->polygons.data(), count,
                                                           search->points.data(), search->flags.data(),
                                                           search->straightPolygons.data(), &points, kLongestPath)) ||
            points == 0)
        {
            return NavPathStatus::None;
        }
        corners.reserve(static_cast<std::size_t>(points));
        for (int i = 0; i < points; ++i)
        {
            const float *const at = search->points.data() + i * 3;
            corners.emplace_back(at[0], at[1], at[2]);
        }
        return complete && points < kLongestPath ? NavPathStatus::Complete : NavPathStatus::Partial;
    }

    std::optional<Vector3> NavMesh::Raycast(const Vector3 &from, const Vector3 &to, const float reach) const
    {
        if (!_state || !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z))
        {
            return std::nullopt;
        }
        const State::Lease search(*_state);
        const auto start = search.Nearest(from, reach);
        if (!start)
        {
            return std::nullopt;
        }
        const float end[3] = {to.x, to.y, to.z};
        const auto edge = EdgeOnRay(*_state->mesh, *start, end);
        if (!edge)
        {
            return std::nullopt;
        }
        float at[3];
        dtVlerp(at, start->at, end, edge->second);
        return search.OnSurface(edge->first, at);
    }

    std::optional<Vector3> NavMesh::Walk(const Vector3 &from, const Vector3 &to, const float reach) const
    {
        if (!_state || !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z))
        {
            return std::nullopt;
        }
        const State::Lease search(*_state);
        const auto start = search.Nearest(from, reach);
        if (!start)
        {
            return std::nullopt;
        }
        const float end[3] = {to.x, to.y, to.z};
        float at[3];
        int count = 0;
        constexpr int kVisited = 64;
        if (dtStatusFailed(search->query->moveAlongSurface(start->polygon, start->at, end, &kEverything, at,
                                                           search->polygons.data(), &count, kVisited)) ||
            count == 0)
        {
            return Vector3(start->at[0], start->at[1], start->at[2]);
        }
        return search.OnSurface(search->polygons[static_cast<std::size_t>(count - 1)], at);
    }

    Vector3 NavMesh::PointAt(const float u, const float v, const float w) const
    {
        // By area over the triangles, so every place is as likely
        const std::vector<Vector3> triangles = GetTriangles();
        const auto area = [&](const std::size_t i)
        {
            const Vector3 &a = triangles[i];
            const Vector3 &b = triangles[i + 1];
            const Vector3 &c = triangles[i + 2];
            return std::abs((static_cast<double>(b.x) - a.x) * (static_cast<double>(c.z) - a.z) -
                            (static_cast<double>(c.x) - a.x) * (static_cast<double>(b.z) - a.z));
        };
        double total = 0;
        for (std::size_t i = 0; i < triangles.size(); i += 3)
        {
            total += area(i);
        }
        double left = total * std::clamp(static_cast<double>(u), 0.0, 1.0);
        for (std::size_t i = 0; i < triangles.size(); i += 3)
        {
            left -= area(i);
            if (left <= 0 || i + 3 == triangles.size())
            {
                const float root = std::sqrt(std::clamp(v, 0.0f, 1.0f));
                const float side = std::clamp(w, 0.0f, 1.0f);
                const float a = 1 - root;
                const float b = root * (1 - side);
                const float c = root * side;
                const Vector3 &p = triangles[i];
                const Vector3 &q = triangles[i + 1];
                const Vector3 &r = triangles[i + 2];
                return {p.x * a + q.x * b + r.x * c, p.y * a + q.y * b + r.y * c, p.z * a + q.z * b + r.z * c};
            }
        }
        return {0, 0, 0};
    }

#else // without the module there is never a mesh, so nothing here is reached with one

    struct NavMesh::State
    {
    };

    namespace
    {
        std::unexpected<std::string> NotInBuild()
        {
            return std::unexpected(std::string("this build has no navigation module (N2ENGINE_USE_NAVIGATION, build.modules)"));
        }
    }

    bool NavMesh::IsInBuild() { return false; }
    std::expected<std::shared_ptr<NavMesh>, std::string> NavMesh::Bake(std::span<const Vector3>, std::span<const std::uint32_t>,
                                                                      const NavMeshSettings &, Jobs::WorkerPool &)
    {
        return NotInBuild();
    }
    std::vector<std::byte> NavMesh::ToBytes() const { return {}; }
    std::expected<std::shared_ptr<NavMesh>, std::string> NavMesh::FromBytes(std::span<const std::byte>) { return NotInBuild(); }
    std::size_t NavMesh::GetTileCount() const { return 0; }
    std::size_t NavMesh::GetPolygonCount() const { return 0; }
    std::vector<Vector3> NavMesh::GetTriangles() const { return {}; }
    std::optional<Vector3> NavMesh::NearestPoint(const Vector3 &, float) const { return std::nullopt; }
    NavPathStatus NavMesh::FindPath(const Vector3 &, const Vector3 &, std::vector<Vector3> &corners, float) const
    {
        corners.clear();
        return NavPathStatus::None;
    }
    std::optional<Vector3> NavMesh::Raycast(const Vector3 &, const Vector3 &, float) const { return std::nullopt; }
    std::optional<Vector3> NavMesh::Walk(const Vector3 &, const Vector3 &, float) const { return std::nullopt; }
    Vector3 NavMesh::PointAt(float, float, float) const { return {0, 0, 0}; }

#endif

    NavMesh::NavMesh() = default;
    NavMesh::~NavMesh() = default;

    void NavMesh::TakeFrom(NavMesh &other)
    {
        _settings = other._settings;
        _state = std::move(other._state);
    }
}

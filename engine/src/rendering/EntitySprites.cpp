#include "engine/rendering/EntitySprites.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <iterator>
#include <tuple>
#include <utility>

#include <renderer/common/BlendCutOut.hpp>

#include <math/DeterministicMath.hpp>

#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/io/AssetIds.hpp"
#include "engine/io/Resources.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/rendering/ShapeMesh2D.hpp"
#include "InstanceModel.hpp"
#include "PerFrameStats.hpp"

namespace N2Engine::Rendering
{
    using Renderer::Common::Vertex;

    namespace
    {
        PerFrameStats<EntitySpriteStats> s_stats;

        /// How many passes a texture is kept for without an entity that has it, and how often that is looked at
        constexpr std::uint64_t kKeptPasses = 120;
        constexpr std::uint64_t kDropEvery = 64;

        constexpr std::size_t kCorners = kCircleSegments2D;
        constexpr std::size_t VerticesOf(const std::uint32_t look) { return look % 2 != 0 ? kCorners : 4; }
        /// Triangles from the first vertex to each side
        constexpr std::size_t IndicesOf(const std::uint32_t look) { return (VerticesOf(look) - 2) * 3; }

        /// The corners, counter-clockwise, from (0, 0) to (1, 1)
        using Corner = std::array<float, 2>;
        constexpr std::array<Corner, 4> kRectangle{{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}};
        const std::array<Corner, kCorners> &Circle()
        {
            static const std::array<Corner, kCorners> corners = []
            {
                std::array<Corner, kCorners> made{};
                for (std::size_t i = 0; i < kCorners; ++i)
                {
                    const float angle = 2.0f * 3.14159265358979f * static_cast<float>(i) / static_cast<float>(kCorners);
                    made[i] = {0.5f + 0.5f * static_cast<float>(Math::Cos(angle)), 0.5f + 0.5f * static_cast<float>(Math::Sin(angle))};
                }
                return made;
            }();
            return corners;
        }
    }

    EntitySpriteStats EntitySprites::GetFrameStats(const Renderer::Common::IRenderer *renderer)
    {
        return s_stats.Get(renderer);
    }

    void EntitySprites::BeginWithout(const Renderer::Common::IRenderer &renderer)
    {
        s_stats.Begin(renderer);
    }

    std::uint64_t EntitySprites::PlaceOf(const int sortKey, const float depth)
    {
        // The bits of a float rise with it once the sign is out of the way. Adding 0 makes -0 the same as 0
        const auto bits = std::bit_cast<std::uint32_t>(std::isfinite(depth) ? depth + 0.0f : 0.0f);
        const std::uint32_t rising = (bits & 0x80000000u) != 0 ? ~bits : bits | 0x80000000u;
        const std::uint32_t order = static_cast<std::uint32_t>(sortKey) ^ 0x80000000u;
        return static_cast<std::uint64_t>(order) << 32 | static_cast<std::uint32_t>(~rising); // the farthest first
    }

    void EntitySprites::Prepare(const Math::UUID &uuid, Kept &kept)
    {
        const bool isNew = kept.lastUsed == 0;
        kept.lastUsed = _pass;
        if (uuid == Math::UUID::ZERO)
        {
            return;
        }
        // Asked for each time, so that a reloaded asset shows; what is missing is searched for once only
        IO::Resources &resources = IO::Resources::Instance();
        if (auto now = isNew ? resources.LoadByUUID<Texture>(uuid) : resources.GetAsset<Texture>(uuid))
        {
            kept.texture = std::move(now);
        }
        if (!kept.texture && !kept.warned)
        {
            kept.warned = true;
            Logger::Warn(std::format("Entities with a Sprite: there is no texture {}, and those that have it are plain",
                                     IO::AssetIdToText(uuid)));
        }
    }

    void EntitySprites::Begin(const Renderer::Common::IRenderer &renderer, const Camera &camera, const ECS::Entities &entities)
    {
        s_stats.Begin(renderer);
        _renderer = &renderer;
        _textures.clear();
        _items.clear();
        _next = 0;
        if (++_pass % kDropEvery == 0)
        {
            std::erase_if(_kept, [this](const auto &entry) { return _pass - entry.second.lastUsed >= kKeptPasses; });
        }

        const std::array reads{ECS::IdOf<ECS::Position>(), ECS::IdOf<ECS::Sprite>()};
        const std::array optional{ECS::IdOf<ECS::Rotation>(), ECS::IdOf<ECS::Scale>(), ECS::IdOf<ECS::Tint>()};
        const std::vector<ECS::ChunkView> chunks = entities.Chunks(reads, optional);
        if (chunks.empty())
        {
            return;
        }
        if (_pieces.size() < chunks.size())
        {
            _pieces.resize(chunks.size());
        }
        Jobs::WorkerPool &pool = Jobs::WorkerPool::Shared();

        const Frustum frustum = camera.GetViewFrustum();
        const auto &view = camera.GetViewMatrix();
        pool.ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            const ECS::ChunkView &chunk = chunks[range.chunk];
            Piece &piece = _pieces[range.chunk];
            const auto positions = chunk.Read<ECS::Position>();
            const auto sprites = chunk.Read<ECS::Sprite>();
            const auto rotations = chunk.TryRead<ECS::Rotation>();
            const auto scales = chunk.TryRead<ECS::Scale>();
            const auto tints = chunk.TryRead<ECS::Tint>();
            piece.textures.clear();
            piece.shapes.clear();
            piece.items.clear();
            piece.culled = 0;
            std::uint32_t texture = 0; // the last one's, in piece.textures
            for (std::size_t i = 0; i < positions.size(); ++i)
            {
                const ECS::Sprite &sprite = sprites[i];
                Renderer::Common::MeshInstance instance;
                // The rectangle in the entity's own plane, turned over around its position by a flip
                const float turnX = sprite.flipX ? -sprite.size.x : sprite.size.x;
                const float turnY = sprite.flipY ? -sprite.size.y : sprite.size.y;
                const float centre[3] = {(0.5f - sprite.pivot.x) * turnX, (0.5f - sprite.pivot.y) * turnY, 0.0f};
                const float half[3] = {0.5f * std::abs(sprite.size.x), 0.5f * std::abs(sprite.size.y), 0.0f};
                if (!InstanceModel::Write(positions[i], rotations.empty() ? ECS::Rotation{} : rotations[i],
                                          scales.empty() ? ECS::Scale{} : scales[i], instance) ||
                    !std::isfinite(centre[0] + centre[1] + half[0] + half[1]) ||
                    !std::isfinite(sprite.regionOffset.x + sprite.regionOffset.y + sprite.regionSize.x + sprite.regionSize.y))
                {
                    continue; // nothing to see
                }
                float middle[3];
                float reach[3];
                InstanceModel::WorldBox(instance, centre, half, middle, reach);
                if (!InstanceModel::MayBeInView(frustum, middle, reach))
                {
                    ++piece.culled;
                    continue;
                }
                if (piece.textures.empty() || *piece.textures[texture] != sprite.texture)
                {
                    const auto found = std::ranges::find_if(piece.textures, [&](const Math::UUID *t) { return *t == sprite.texture; });
                    texture = static_cast<std::uint32_t>(found - piece.textures.begin());
                    if (found == piece.textures.end())
                    {
                        piece.textures.push_back(&sprite.texture);
                    }
                }
                Shape &shape = piece.shapes.emplace_back();
                for (std::size_t row = 0; row < 3; ++row)
                {
                    const float *m = instance.model + row * 4;
                    shape.right[row] = m[0] * turnX;
                    shape.up[row] = m[1] * turnY;
                    shape.corner[row] = middle[row] - 0.5f * (shape.right[row] + shape.up[row]);
                }
                shape.uv[0] = sprite.regionOffset.x;
                shape.uv[1] = sprite.regionOffset.y;
                shape.uvSize[0] = sprite.regionSize.x;
                shape.uvSize[1] = sprite.regionSize.y;
                const ECS::Tint tint = tints.empty() ? ECS::Tint{} : tints[i];
                shape.color[0] = tint.r;
                shape.color[1] = tint.g;
                shape.color[2] = tint.b;
                shape.color[3] = tint.a;
                // As Scene::Render reckons it for objects
                const ECS::Position &p = positions[i];
                const float depth = -(view(2, 0) * p.x + view(2, 1) * p.y + view(2, 2) * p.z + view(2, 3));
                piece.items.push_back({.place = PlaceOf(sprite.sortingOrder, depth),
                                       .look = texture * 4 + (sprite.additive ? 2u : 0u) + (sprite.circle ? 1u : 0u),
                                       .sprite = static_cast<std::uint32_t>(piece.items.size())});
            }
        });

        // Their textures, on this thread, and where each chunk's go
        EntitySpriteStats &stats = s_stats.Current();
        std::size_t total = 0;
        for (std::size_t i = 0; i < chunks.size(); ++i)
        {
            Piece &piece = _pieces[i];
            piece.first = total;
            total += piece.items.size();
            stats.culled += piece.culled;
            piece.indices.clear();
            for (const Math::UUID *const uuid : piece.textures)
            {
                Kept &kept = _kept[*uuid];
                if (kept.lastUsed != _pass)
                {
                    Prepare(*uuid, kept);
                    kept.index = static_cast<std::uint32_t>(_textures.size());
                    _textures.push_back(&kept);
                }
                piece.indices.push_back(kept.index);
            }
        }
        stats.drawn += static_cast<std::uint32_t>(total);
        _shapes.resize(total);
        _items.resize(total);
        pool.ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            const Piece &piece = _pieces[range.chunk];
            std::ranges::copy(piece.shapes, _shapes.begin() + static_cast<std::ptrdiff_t>(piece.first));
            for (std::size_t i = 0; i < piece.items.size(); ++i)
            {
                const Item &item = piece.items[i];
                _items[piece.first + i] = {.place = item.place,
                                           .look = piece.indices[item.look / 4] * 4 + item.look % 4,
                                           .sprite = static_cast<std::uint32_t>(piece.first + i)};
            }
        });
        const auto before = [](const Item &a, const Item &b)
        { return std::tie(a.place, a.look, a.sprite) < std::tie(b.place, b.look, b.sprite); };
        if (!std::ranges::is_sorted(_items, before)) // they are when a game has one texture and one order
        {
            std::ranges::sort(_items, before);
        }
    }

    void EntitySprites::DrawBefore(SpriteBatcher &batcher, const int sortKey, const float depth)
    {
        if (_next == _items.size())
        {
            return;
        }
        const std::uint64_t place = PlaceOf(sortKey, depth);
        const auto end = std::partition_point(_items.begin() + static_cast<std::ptrdiff_t>(_next), _items.end(),
                                              [place](const Item &item) { return item.place < place; });
        DrawUpTo(batcher, static_cast<std::size_t>(end - _items.begin()));
    }

    void EntitySprites::DrawRest(SpriteBatcher &batcher)
    {
        DrawUpTo(batcher, _items.size());
    }

    void EntitySprites::DrawUpTo(SpriteBatcher &batcher, const std::size_t end)
    {
        while (_next < end)
        {
            const std::size_t first = _next;
            const std::uint32_t look = _items[first].look / 2;
            std::size_t vertices = 0;
            std::size_t indices = 0;
            for (; _next < end && _items[_next].look / 2 == look; ++_next)
            {
                const std::size_t more = VerticesOf(_items[_next].look);
                if (vertices + more > SpriteBatcher::MaxBatchVertices)
                {
                    break;
                }
                vertices += more;
                indices += IndicesOf(_items[_next].look);
            }
            DrawRun(batcher, first, _next, vertices, indices);
        }
    }

    void EntitySprites::DrawRun(SpriteBatcher &batcher, const std::size_t first, const std::size_t end, const std::size_t vertices,
                                const std::size_t indices)
    {
        // Where the vertices and indices of every so many sprites begin
        constexpr std::size_t kGrain = 1024;
        struct Start
        {
            std::size_t vertex;
            std::size_t index;
        };
        std::vector<Start> starts;
        Start at{};
        for (std::size_t i = first; i < end; ++i)
        {
            if ((i - first) % kGrain == 0)
            {
                starts.push_back(at);
            }
            at.vertex += VerticesOf(_items[i].look);
            at.index += IndicesOf(_items[i].look);
        }

        Renderer::Common::MeshData data;
        data.vertices.resize(vertices);
        data.indices.resize(indices);
        Jobs::WorkerPool::Shared().ParallelFor(starts.size(), 1, [&](const Jobs::JobRange &range)
        {
            Vertex *vertex = data.vertices.data() + starts[range.chunk].vertex;
            std::uint32_t *index = data.indices.data() + starts[range.chunk].index;
            const std::size_t from = first + range.chunk * kGrain;
            for (std::size_t i = from; i < std::min(from + kGrain, end); ++i)
            {
                const Shape &shape = _shapes[_items[i].sprite];
                const auto base = static_cast<std::uint32_t>(vertex - data.vertices.data());
                const auto add = [&](const Corner &corner)
                {
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        vertex->position[axis] = shape.corner[axis] + corner[0] * shape.right[axis] + corner[1] * shape.up[axis];
                    }
                    vertex->normal[2] = 1.0f;
                    vertex->texCoord[0] = shape.uv[0] + corner[0] * shape.uvSize[0];
                    vertex->texCoord[1] = shape.uv[1] + corner[1] * shape.uvSize[1];
                    std::ranges::copy(shape.color, vertex->color);
                    vertex->tangent[0] = 1.0f;
                    vertex->tangent[3] = 1.0f;
                    ++vertex;
                };
                if (_items[i].look % 2 != 0)
                {
                    std::ranges::for_each(Circle(), add);
                }
                else
                {
                    std::ranges::for_each(kRectangle, add);
                }
                const auto count = static_cast<std::uint32_t>(VerticesOf(_items[i].look));
                for (std::uint32_t corner = 2; corner < count; ++corner)
                {
                    *index++ = base;
                    *index++ = base + corner - 1;
                    *index++ = base + corner;
                }
            }
        });

        const std::uint32_t look = _items[first].look;
        const std::shared_ptr<Texture> &texture = _textures[look / 4]->texture;
        if (!_look)
        {
            _look = Material::Create(ShadingModel::Unlit);
        }
        _look->SetBaseColorTexture(texture);
        _look->SetBlendMode(look / 2 % 2 != 0 ? BlendMode::Additive : BlendMode::Alpha);
        // One cut-out for all of them, where a renderer cannot blend: a tint's alpha is left out of it
        const bool blends = _renderer->SupportsBlending() || _renderer->SupportsOptInBlending();
        _look->SetBlendDiscardBelow(Renderer::Common::BlendCutOutBelow(texture != nullptr, blends, 1.0f));
        batcher.DrawShapes(std::move(data), *_look, static_cast<std::uint32_t>(end - first));
    }
}

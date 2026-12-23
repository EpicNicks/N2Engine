#include "engine/rendering/EntityLooks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <span>
#include <string>

#include "engine/Logger.hpp"
#include "engine/common/UUIDHash.hpp"
#include "engine/io/AssetIds.hpp"
#include "engine/io/Resources.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/rendering/MeshPass.hpp"
#include "engine/rendering/Shader.hpp"
#include "InstanceModel.hpp"
#include "PerFrameStats.hpp"

namespace N2Engine::Rendering
{
    using Renderer::Common::MeshInstance;

    namespace
    {
        PerFrameStats<EntityLookStats> s_stats;

        /// How many passes a look is kept for without an entity that has it, and how often that is looked at
        constexpr std::uint64_t kKeptPasses = 120;
        constexpr std::uint64_t kDropEvery = 64;
    }

    EntityLooks::~EntityLooks()
    {
        Release(true);
    }

    EntityLookStats EntityLooks::GetFrameStats(const Renderer::Common::IRenderer *renderer)
    {
        return s_stats.Get(renderer);
    }

    std::size_t EntityLooks::LookHash::operator()(const ECS::Look &look) const
    {
        std::size_t hash = UUIDHash{}(look.mesh);
        for (std::size_t i = 0; i < ECS::Look::kMaterials; ++i)
        {
            hash = hash * 31 + UUIDHash{}(look.Material(i));
        }
        return hash;
    }

    void EntityLooks::Warn(Kept &kept, const std::string &why)
    {
        if (!kept.warned)
        {
            kept.warned = true;
            Logger::Warn("Entities with a Look: " + why);
        }
    }

    /// The assets of a look, loaded when it is new, and what this pass needs to know of them
    void EntityLooks::Prepare(const ECS::Look &look, Kept &kept)
    {
        IO::Resources &resources = IO::Resources::Instance();
        const bool isNew = kept.lastUsed == 0;
        // Asked for each time, so that a reloaded asset shows; what is missing is searched for once only
        const auto find = [&]<typename T>(const Math::UUID &uuid, std::shared_ptr<T> &asset)
        {
            if (auto now = isNew ? resources.LoadByUUID<T>(uuid) : resources.GetAsset<T>(uuid))
            {
                asset = std::move(now);
            }
        };
        kept.lastUsed = _pass;
        if (look.mesh == Math::UUID::ZERO)
        {
            Warn(kept, "one has no mesh, and is not drawn");
            return;
        }
        if (isNew)
        {
            kept.mesh = Mesh::FindBuiltin(look.mesh);
            kept.materials.resize(ECS::Look::kMaterials);
        }
        if (!kept.mesh || !kept.mesh->IsBuiltin())
        {
            find(look.mesh, kept.mesh);
        }
        if (!kept.mesh)
        {
            Warn(kept, std::format("there is no mesh {}, and those that have it are not drawn", IO::AssetIdToText(look.mesh)));
            return;
        }
        const std::size_t submeshes = kept.mesh->GetSubmeshCount();
        if (submeshes > ECS::Look::kMaterials)
        {
            Warn(kept, std::format("the mesh {} has {} submeshes, and a Look has materials for {}. The others are white.",
                                   kept.mesh->GetDebugName(), submeshes, ECS::Look::kMaterials));
        }

        kept.opaque = kept.blended = false;
        kept.mayCull = MeshPass::IsCulling();
        for (std::size_t i = 0; i < submeshes; ++i)
        {
            std::shared_ptr<Material> none;
            std::shared_ptr<Material> &material = i < ECS::Look::kMaterials ? kept.materials[i] : none;
            if (i < ECS::Look::kMaterials && look.Material(i) != Math::UUID::ZERO)
            {
                find(look.Material(i), material);
                if (!material)
                {
                    Warn(kept, std::format("there is no material {}", IO::AssetIdToText(look.Material(i))));
                }
            }
            const Material &drawn = material ? *material : *Material::GetDefault();
            (MeshDrawing::QueueFor(drawn) == RenderQueue::Opaque ? kept.opaque : kept.blended) = true;
            if (const auto &shader = drawn.GetShader(); shader && shader->HasVertexStage())
            {
                kept.mayCull = false; // it may draw outside the mesh's box
            }
        }
        const Math::Vector3 centre = kept.mesh->GetBounds().GetCenter();
        const Math::Vector3 half = kept.mesh->GetBounds().GetExtents();
        kept.centre[0] = centre.x;
        kept.centre[1] = centre.y;
        kept.centre[2] = centre.z;
        kept.half[0] = half.x;
        kept.half[1] = half.y;
        kept.half[2] = half.z;
    }

    void EntityLooks::BeginWithout(const Renderer::Common::IRenderer &renderer)
    {
        s_stats.Begin(renderer);
    }

    void EntityLooks::Begin(Renderer::Common::IRenderer &renderer, const Camera &camera, const ECS::Entities &entities)
    {
        s_stats.Begin(renderer);
        _renderer = &renderer;
        if (++_pass % kDropEvery == 0)
        {
            DropUnused();
        }
        const auto &view = camera.GetViewMatrix();
        for (int i = 0; i < 4; ++i)
        {
            _towards[i] = -view(2, i); // the camera looks down its -Z axis
        }
        _drawn.clear();
        _blended.clear();

        const std::array reads{ECS::IdOf<ECS::Position>(), ECS::IdOf<ECS::Look>()};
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

        // Which looks there are, chunk by chunk
        pool.ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            Piece &piece = _pieces[range.chunk];
            const auto looks = chunks[range.chunk].Read<ECS::Look>();
            piece.looks.clear();
            piece.lookOf.resize(looks.size());
            std::uint32_t last = 0;
            for (std::size_t i = 0; i < looks.size(); ++i)
            {
                if (piece.looks.empty() || *piece.looks[last].look != looks[i])
                {
                    const auto found = std::ranges::find_if(piece.looks, [&](const Local &l) { return *l.look == looks[i]; });
                    last = static_cast<std::uint32_t>(found - piece.looks.begin());
                    if (found == piece.looks.end())
                    {
                        piece.looks.push_back({.look = &looks[i]});
                    }
                }
                piece.lookOf[i] = last;
            }
        });

        // Their assets, on this thread
        for (std::size_t i = 0; i < chunks.size(); ++i)
        {
            for (Local &local : _pieces[i].looks)
            {
                Kept &kept = _kept[*local.look];
                if (kept.lastUsed != _pass)
                {
                    Prepare(*local.look, kept);
                    kept.counts[0] = kept.counts[1] = 0;
                    _drawn.push_back(&kept);
                }
                local.kept = &kept;
            }
        }

        const Frustum frustum = camera.GetViewFrustum();
        pool.ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            const ECS::ChunkView &chunk = chunks[range.chunk];
            Piece &piece = _pieces[range.chunk];
            const auto positions = chunk.Read<ECS::Position>();
            const auto rotations = chunk.TryRead<ECS::Rotation>();
            const auto scales = chunk.TryRead<ECS::Scale>();
            const auto tints = chunk.TryRead<ECS::Tint>();
            piece.culled = 0;
            piece.instances.clear();
            piece.of.clear();
            for (std::size_t i = 0; i < positions.size(); ++i)
            {
                Local &local = piece.looks[piece.lookOf[i]];
                const Kept &kept = *local.kept;
                if (!kept.mesh)
                {
                    continue;
                }
                MeshInstance &instance = piece.instances.emplace_back();
                if (!InstanceModel::Write(positions[i], rotations.empty() ? ECS::Rotation{} : rotations[i],
                                          scales.empty() ? ECS::Scale{} : scales[i], instance))
                {
                    piece.instances.pop_back();
                    continue;
                }
                if (kept.mayCull)
                {
                    float middle[3];
                    float reach[3];
                    InstanceModel::WorldBox(instance, kept.centre, kept.half, middle, reach);
                    if (!InstanceModel::MayBeInView(frustum, middle, reach))
                    {
                        piece.instances.pop_back();
                        ++piece.culled;
                        continue;
                    }
                }
                InstanceModel::SetColor(instance, tints.empty() ? ECS::Tint{} : tints[i]);
                const std::uint32_t mirrored = !scales.empty() && scales[i].x * scales[i].y * scales[i].z < 0.0f ? 1 : 0;
                piece.of.push_back(piece.lookOf[i] * 2 + mirrored);
                ++local.counts[mirrored];
            }
        });

        // Where each chunk's go: all of a look in a row, the mirrored ones last
        EntityLookStats &stats = s_stats.Current();
        for (std::size_t i = 0; i < chunks.size(); ++i)
        {
            stats.culled += _pieces[i].culled;
            for (Local &local : _pieces[i].looks)
            {
                for (const std::size_t mirrored : {0u, 1u})
                {
                    local.next[mirrored] = local.kept->counts[mirrored]; // among its look's, for now
                    local.kept->counts[mirrored] += local.counts[mirrored];
                }
            }
        }
        std::size_t total = 0;
        for (Kept *const kept : _drawn)
        {
            kept->first = total;
            total += kept->counts[0] + kept->counts[1];
        }
        _instances.resize(total);
        pool.ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            Piece &piece = _pieces[range.chunk];
            for (Local &local : piece.looks)
            {
                local.next[0] += local.kept->first;
                local.next[1] += local.kept->first + local.kept->counts[0];
            }
            for (std::size_t i = 0; i < piece.instances.size(); ++i)
            {
                _instances[piece.looks[piece.of[i] / 2].next[piece.of[i] % 2]++] = piece.instances[i];
            }
        });

        std::erase_if(_drawn, [](const Kept *kept) { return kept->counts[0] + kept->counts[1] == 0; });
        stats.entities += static_cast<std::uint32_t>(total);
        stats.batches += static_cast<std::uint32_t>(_drawn.size());
        for (std::size_t look = 0; look < _drawn.size(); ++look)
        {
            const Kept &kept = *_drawn[look];
            if (!kept.blended)
            {
                continue;
            }
            float nearest = std::numeric_limits<float>::max();
            float farthest = std::numeric_limits<float>::lowest();
            for (const MeshInstance &instance : std::span(_instances).subspan(kept.first, kept.counts[0] + kept.counts[1]))
            {
                nearest = std::min(nearest, DepthOf(instance));
                farthest = std::max(farthest, DepthOf(instance));
            }
            const float depth = nearest + 0.5f * (farthest - nearest);
            _blended.push_back({.look = look, .depth = std::isfinite(depth) ? depth : 0.0f}); // keeps a sort's order strict
        }
    }

    float EntityLooks::DepthOf(const MeshInstance &instance) const
    {
        return _towards[0] * instance.model[3] + _towards[1] * instance.model[7] + _towards[2] * instance.model[11] + _towards[3];
    }

    void EntityLooks::DrawOpaque()
    {
        for (Kept *const kept : _drawn)
        {
            if (kept->opaque)
            {
                Draw(*kept, RenderQueue::Opaque);
            }
        }
    }

    void EntityLooks::DrawBlended(const Blended &entry)
    {
        Kept &kept = *_drawn[entry.look];
        SortBackToFront(kept.first, kept.counts[0]);
        SortBackToFront(kept.first + kept.counts[0], kept.counts[1]);
        Draw(kept, RenderQueue::Transparent);
    }

    void EntityLooks::SortBackToFront(const std::size_t first, const std::size_t count)
    {
        _depths.clear();
        for (std::size_t i = 0; i < count; ++i)
        {
            const float depth = DepthOf(_instances[first + i]);
            _depths.emplace_back(std::isfinite(depth) ? -depth : 0.0f, static_cast<std::uint32_t>(first + i));
        }
        std::ranges::sort(_depths); // those at one depth in the store's order
        _sorted.clear();
        for (const auto &[depth, index] : _depths)
        {
            _sorted.push_back(_instances[index]);
        }
        std::ranges::copy(_sorted, _instances.begin() + static_cast<std::ptrdiff_t>(first));
    }

    void EntityLooks::Draw(Kept &kept, const RenderQueue queue)
    {
        using Renderer::Common::RenderState;
        const std::span<const MeshInstance> all = std::span(_instances).subspan(kept.first, kept.counts[0] + kept.counts[1]);
        kept.resources.Bind(_renderer);
        if (kept.resources.DrawInstanced(kept.mesh, kept.materials, Material::GetDefault(), all.first(kept.counts[0]),
                                         all.subspan(kept.counts[0]), Common::Color::White, queue,
                                         queue == RenderQueue::Opaque ? RenderState::Opaque() : RenderState::Transparent()) == 0)
        {
            Warn(kept, std::format("the renderer cannot make the mesh {} or its materials", kept.mesh->GetDebugName()));
        }
    }

    void EntityLooks::DropUnused()
    {
        std::erase_if(_kept, [this](auto &entry)
        {
            Kept &kept = entry.second;
            if (_pass - kept.lastUsed < kKeptPasses)
            {
                return false;
            }
            kept.resources.Release(true);
            return true;
        });
    }

    void EntityLooks::Release(const bool callRenderer)
    {
        for (auto &[look, kept] : _kept)
        {
            kept.resources.Release(callRenderer);
        }
        _kept.clear();
        _drawn.clear();
        _blended.clear();
        _renderer = nullptr;
    }
}

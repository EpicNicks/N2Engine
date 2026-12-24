#include "engine/rendering/MeshPass.hpp"

#include <algorithm>
#include <functional>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "PerFrameStats.hpp"

namespace N2Engine::Rendering
{
    namespace
    {
        MeshBatching s_batching = MeshBatching::Runs;
        bool s_culling = true;
        PerFrameStats<MeshPassStats> s_stats;

        /// How many passes a look's GPU shares are kept for without a draw, and how often that is looked at
        constexpr std::uint64_t kKeptPasses = 120;
        constexpr std::uint64_t kDropEvery = 64;

        /// Whether the asset at an address is still the one it was
        template <typename T>
        bool IsStill(const std::weak_ptr<const T> &known, const std::shared_ptr<T> &now)
        {
            return !known.owner_before(now) && !now.owner_before(known);
        }
    }

    MeshPass::~MeshPass()
    {
        Release(true);
    }

    void MeshPass::SetBatching(const MeshBatching batching)
    {
        s_batching = batching;
    }

    MeshBatching MeshPass::GetBatching()
    {
        return s_batching;
    }

    void MeshPass::SetCulling(const bool enabled)
    {
        s_culling = enabled;
    }

    bool MeshPass::IsCulling()
    {
        return s_culling;
    }

    MeshPassStats MeshPass::GetFrameStats(const Renderer::Common::IRenderer *renderer)
    {
        return s_stats.Get(renderer);
    }

    std::size_t MeshPass::LookHash::operator()(const Look &look) const
    {
        std::size_t hash = std::hash<const void *>{}(look.mesh);
        for (const Material *material : look.materials)
        {
            hash = hash * 31 + std::hash<const void *>{}(material);
        }
        return hash;
    }

    void MeshPass::Describe(const MeshRenderer &mesh, Look &look)
    {
        look.mesh = mesh.GetDrawnMesh().get();
        look.materials.clear();
        const std::vector<std::shared_ptr<Material>> &materials = mesh.GetMaterials();
        for (std::size_t i = 0; i < look.mesh->GetSubmeshCount(); ++i)
        {
            look.materials.push_back(i < materials.size() ? materials[i].get() : nullptr);
        }
    }

    void MeshPass::Begin(Renderer::Common::IRenderer &renderer, const Camera &camera)
    {
        s_stats.Begin(renderer);
        _renderer = &renderer;
        _frustum = camera.GetViewFrustum();
        _batching = s_batching;
        _culling = s_culling;
        _groupCount = 0;
        _groupOf.clear();
        if (++_pass % kDropEvery == 0)
        {
            DropUnused();
        }
    }

    bool MeshPass::Admit(const MeshRenderer &mesh)
    {
        if (!mesh.GetDrawnMesh())
        {
            return false;
        }
        if (_culling && !mesh.MayBeInView(_frustum))
        {
            ++s_stats.Current().culled;
            return false;
        }
        ++s_stats.Current().meshes;
        return true;
    }

    void MeshPass::Submit(MeshRenderer &mesh)
    {
        if (_batching == MeshBatching::Off)
        {
            mesh.RenderInQueue(_renderer, Renderer::Common::RenderState::Opaque(), RenderQueue::Opaque);
            return;
        }
        // The one before it is most often alike, with either way of batching
        if (_groupCount > 0 && _groups[_groupCount - 1].front()->DrawsTheSameAs(mesh))
        {
            _groups[_groupCount - 1].push_back(&mesh);
            return;
        }
        if (_batching == MeshBatching::Runs)
        {
            BeforeOther();
        }
        else
        {
            Describe(mesh, _look);
            if (const auto [known, isNew] = _groupOf.try_emplace(_look, _groupCount); !isNew)
            {
                _groups[known->second].push_back(&mesh);
                return;
            }
        }
        if (_groupCount == _groups.size())
        {
            _groups.emplace_back();
        }
        std::vector<MeshRenderer *> &group = _groups[_groupCount++];
        group.clear();
        group.push_back(&mesh);
    }

    void MeshPass::BeforeOther()
    {
        if (_batching != MeshBatching::Any)
        {
            Finish();
        }
    }

    void MeshPass::Finish()
    {
        for (std::size_t i = 0; i < _groupCount; ++i)
        {
            Draw(_groups[i]);
        }
        _groupCount = 0;
        _groupOf.clear();
    }

    void MeshPass::Draw(const std::vector<MeshRenderer *> &alike)
    {
        const Renderer::Common::RenderState state = Renderer::Common::RenderState::Opaque();
        if (alike.size() < MinInstances)
        {
            for (MeshRenderer *mesh : alike)
            {
                mesh->RenderInQueue(_renderer, state, RenderQueue::Opaque);
            }
            return;
        }

        _instances.clear();
        _mirrored.clear();
        for (const MeshRenderer *mesh : alike)
        {
            const Positionable *positionable = mesh->GetGameObject().GetPositionable();
            if (!positionable)
            {
                continue;
            }
            const Positionable::Matrix4 &world = positionable->GetWorldMatrix();
            Renderer::Common::MeshInstance &instance =
                (MeshDrawing::IsMirrored(world) ? _mirrored : _instances).emplace_back();
            std::copy_n(world.Data(), 12, instance.model); // the first three rows: the last is 0 0 0 1
        }
        const MeshRenderer &first = *alike.front();
        ResourcesOf(first).DrawInstanced(first.GetDrawnMesh(), first.GetMaterials(), Material::GetDefault(), _instances,
                                         _mirrored, Common::Color::White, RenderQueue::Opaque, state);
        ++s_stats.Current().batches;
        s_stats.Current().batched += static_cast<std::uint32_t>(alike.size());
    }

    MeshDrawing::DrawResources &MeshPass::ResourcesOf(const MeshRenderer &mesh)
    {
        Describe(mesh, _look);
        Kept &kept = _kept[_look];
        const std::shared_ptr<Mesh> &drawn = mesh.GetDrawnMesh();
        const std::vector<std::shared_ptr<Material>> &materials = mesh.GetMaterials();
        const std::size_t slots = std::min(materials.size(), _look.materials.size());

        // An asset freed since, with this one made at its address: the shares are the old one's
        bool same = kept.materials.size() == slots && IsStill(kept.mesh, drawn);
        for (std::size_t i = 0; same && i < slots; ++i)
        {
            same = IsStill(kept.materials[i], materials[i]);
        }
        if (!same)
        {
            kept.resources.Release(true);
            kept.mesh = drawn;
            kept.materials.assign(materials.begin(), materials.begin() + static_cast<std::ptrdiff_t>(slots));
        }
        kept.resources.Bind(_renderer);
        kept.lastUsed = _pass;
        return kept.resources;
    }

    void MeshPass::DropUnused()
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

    void MeshPass::Release(const bool callRenderer)
    {
        for (auto &[look, kept] : _kept)
        {
            kept.resources.Release(callRenderer);
        }
        _kept.clear();
        _groups.clear();
        _groupCount = 0;
        _groupOf.clear();
        _renderer = nullptr;
    }
}

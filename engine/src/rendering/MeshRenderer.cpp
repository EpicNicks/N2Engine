#include "engine/rendering/MeshRenderer.hpp"

#include <cmath>
#include <utility>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/rendering/Shader.hpp"

namespace N2Engine::Rendering
{
    MeshRenderer::MeshRenderer(GameObject &gameObject) : IRenderable(gameObject)
    {
        _gameObject.CreatePositionable();
        RegisterAssetRef(NAMEOF(_mesh), _mesh);
        RegisterAssetRefList(NAMEOF(_materials), _materials);
    }

    MeshRenderer::~MeshRenderer()
    {
        // Normally OnDestroy has released everything already. A component freed without it (its GameObject never
        // joined a scene) may outlive its renderer, so the renderer isn't called.
        _resources.Release(false);
    }

    RenderQueueKey MeshRenderer::GetRenderQueue() const
    {
        if (!DrawsInQueue(RenderQueue::Opaque) && DrawsInQueue(RenderQueue::Transparent))
        {
            return {RenderQueue::Transparent, 0};
        }
        return {};
    }

    bool MeshRenderer::DrawsInQueue(const RenderQueue queue) const
    {
        const std::shared_ptr<Mesh> &mesh = GetDrawnMesh();
        if (!mesh)
        {
            return false;
        }
        for (std::size_t i = 0; i < mesh->GetSubmeshCount(); ++i)
        {
            if (MeshDrawing::QueueFor(MaterialOf(i)) == queue)
            {
                return true;
            }
        }
        return false;
    }

    void MeshRenderer::Render(Renderer::Common::IRenderer *renderer)
    {
        RenderInQueue(renderer, Renderer::Common::RenderState::Opaque(), RenderQueue::Opaque);
        RenderInQueue(renderer, Renderer::Common::RenderState::Transparent(), RenderQueue::Transparent);
    }

    void MeshRenderer::RenderInQueue(Renderer::Common::IRenderer *renderer, const Renderer::Common::RenderState &state,
                                     const RenderQueue queue)
    {
        const std::shared_ptr<Mesh> &mesh = GetDrawnMesh();
        if (!renderer || !mesh)
        {
            return;
        }
        const Positionable *positionable = GetGameObject().GetPositionable();
        if (!positionable)
        {
            return;
        }
        _resources.Bind(renderer);
        _resources.Draw(mesh, _materials, Material::GetDefault(), positionable->GetLocalToWorldMatrix(),
                        Common::Color::White, queue, state);
    }

    void MeshRenderer::InitializeRenderResources(Renderer::Common::IRenderer *renderer)
    {
        if (renderer)
        {
            _resources.Bind(renderer);
        }
    }

    void MeshRenderer::CleanupRenderResources(Renderer::Common::IRenderer *renderer)
    {
        if (!renderer || renderer != _resources.GetRenderer())
        {
            return;
        }
        _resources.Release(true);
    }

    void MeshRenderer::OnDestroy()
    {
        _deformed.reset();
        CleanupRenderResources(_resources.GetRenderer());
    }

    std::size_t MeshRenderer::GetMaterialCount() const
    {
        return _mesh ? _mesh->GetSubmeshCount() : 0;
    }

    std::shared_ptr<Material> MeshRenderer::GetMaterial(const std::size_t index) const
    {
        return index < _materials.size() ? _materials[index] : nullptr;
    }

    void MeshRenderer::SetMaterial(const std::size_t index, std::shared_ptr<Material> material)
    {
        if (index >= _materials.size())
        {
            if (!material)
            {
                return; // already empty
            }
            _materials.resize(index + 1);
        }
        _materials[index] = std::move(material);
    }

    std::shared_ptr<const Material> MeshRenderer::GetEffectiveMaterial(const std::size_t index) const
    {
        if (index < _materials.size() && _materials[index])
        {
            return _materials[index];
        }
        return Material::GetDefault();
    }

    const Material &MeshRenderer::MaterialOf(const std::size_t index) const
    {
        static const Material *fallback = Material::GetDefault().get(); // never freed
        return index < _materials.size() && _materials[index] ? *_materials[index] : *fallback;
    }

    bool MeshRenderer::DrawsTheSameAs(const MeshRenderer &other) const
    {
        const Mesh *mesh = GetDrawnMesh().get();
        if (!mesh || mesh != other.GetDrawnMesh().get())
        {
            return false;
        }
        for (std::size_t i = 0; i < mesh->GetSubmeshCount(); ++i)
        {
            if (&MaterialOf(i) != &other.MaterialOf(i))
            {
                return false;
            }
        }
        return true;
    }

    bool MeshRenderer::MayBeInView(const Frustum &frustum) const
    {
        const Positionable *positionable = GetGameObject().GetPositionable();
        const Mesh *mesh = GetDrawnMesh().get();
        if (!mesh || !positionable)
        {
            return false; // draws nothing
        }
        for (std::size_t i = 0; i < mesh->GetSubmeshCount(); ++i)
        {
            if (const auto &shader = MaterialOf(i).GetShader(); shader && shader->HasVertexStage())
            {
                return true;
            }
        }

        // The box around the mesh's box in the world, as its middle and its reach on each axis
        const Positionable::Matrix4 &world = positionable->GetWorldMatrix();
        const Math::Vector3 centre = mesh->GetBounds().GetCenter();
        const Math::Vector3 half = mesh->GetBounds().GetExtents();
        float middle[3];
        float reach[3];
        for (std::size_t row = 0; row < 3; ++row)
        {
            const float x = world(row, 0), y = world(row, 1), z = world(row, 2);
            middle[row] = x * centre.x + y * centre.y + z * centre.z + world(row, 3);
            reach[row] = std::abs(x) * half.x + std::abs(y) * half.y + std::abs(z) * half.z;
        }
        for (const Math::Vector4 &plane : frustum.planes)
        {
            const float towards = plane.x * middle[0] + plane.y * middle[1] + plane.z * middle[2];
            const float extent = std::abs(plane.x) * reach[0] + std::abs(plane.y) * reach[1] + std::abs(plane.z) * reach[2];
            // Rounding must not hide what just touches the edge; a NaN hides nothing (the comparison is false)
            const float slack = 1e-5f * (std::abs(towards) + std::abs(plane.w) + extent);
            if (towards + plane.w + extent < -slack)
            {
                return false;
            }
        }
        return true;
    }

    std::optional<BoundingBox> MeshRenderer::GetWorldBounds() const
    {
        const Positionable *positionable = GetGameObject().GetPositionable();
        const std::shared_ptr<Mesh> &mesh = GetDrawnMesh();
        if (!mesh || !positionable)
        {
            return std::nullopt;
        }
        return mesh->GetBounds().Transformed(positionable->GetLocalToWorldMatrix());
    }

    std::optional<BoundingBox> MeshRenderer::GetBounds() const
    {
        const std::shared_ptr<Mesh> &mesh = GetDrawnMesh();
        if (!mesh)
        {
            return std::nullopt;
        }
        return mesh->GetBounds();
    }
}

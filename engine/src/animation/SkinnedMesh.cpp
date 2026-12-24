#include "engine/animation/SkinnedMesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

#include "engine/GameObjectScene.hpp"
#include "engine/IRenderable.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/rendering/MeshRenderer.hpp"

namespace N2Engine::Animation
{
    SkinnedMesh::SkinnedMesh(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        RegisterAssetRef(NAMEOF(_skin), _skin);
    }

    std::string SkinnedMesh::GetTypeName() const { return NAMEOF(SkinnedMesh); }

    void SkinnedMesh::OnDestroy() { Release(GetGameObject().GetComponent<Rendering::MeshRenderer>()); }

    void SkinnedMesh::Release(Rendering::MeshRenderer *const renderer)
    {
        if (renderer && _posed && renderer->GetDeformedMesh() == _posed)
        {
            renderer->ClearDeformedMesh();
        }
        _posed.reset();
        _mesh.reset();
        _boundSkin.reset();
        _parent.reset();
        _above.reset();
        _bones.clear();
        _joints.clear();
        _bound = false;
    }

#if N2ENGINE_ANIMATION_ENABLED
    namespace
    {
        /// Vertices in one piece of work: about 50 microseconds
        constexpr std::size_t kPiece = 1024;

        struct Piece
        {
            const Rendering::Mesh *source;
            std::span<const JointMatrix> joints;
            Rendering::Mesh *target;
            std::size_t begin;
            std::size_t end;
            BoundingBox bounds;
        };

        bool IsUnder(const GameObject &object, const GameObject *const above)
        {
            for (std::shared_ptr<GameObject> parent = object.GetParent(); parent; parent = parent->GetParent())
            {
                if (parent.get() == above)
                {
                    return true;
                }
            }
            return false;
        }
    }

    bool SkinnedMesh::Bind(const Rendering::Mesh &mesh)
    {
        const std::string &name = GetGameObject().GetName();
        const std::vector<Skin::Joint> &joints = _skin->GetJoints();
        if (mesh.GetSkinJointCount() > joints.size())
        {
            Logger::Warn(std::format("SkinnedMesh on '{}': the mesh follows {} joints and the skin has {}; it draws unbent", name,
                                     mesh.GetSkinJointCount(), joints.size()));
            return false;
        }
        // The nearest object above with all the bones, or else with the most
        std::size_t most = 0;
        std::shared_ptr<GameObject> above;
        for (std::shared_ptr<GameObject> object = GetGameObject().GetParent(); object && most < joints.size();
             object = object->GetParent())
        {
            const std::vector<GameObject *> objects = FindObjects(*_skin->GetNodes(), *object);
            const auto found = static_cast<std::size_t>(std::ranges::count_if(
                joints, [&](const Skin::Joint &joint) { return objects[joint.node] && objects[joint.node]->GetPositionable(); }));
            if (found <= most)
            {
                continue;
            }
            most = found;
            above = object;
            _bones.clear();
            for (const Skin::Joint &joint : joints)
            {
                GameObject *const bone = objects[joint.node];
                _bones.push_back(bone && bone->GetPositionable() ? bone->weak_from_this() : std::weak_ptr<GameObject>{});
            }
        }
        if (most < joints.size())
        {
            Logger::Warn(std::format("SkinnedMesh on '{}': found {} of the skin's {} bones above it{}", name, most, joints.size(),
                                     most == 0 ? "; it draws unbent" : ""));
        }
        if (most == 0)
        {
            return false;
        }
        const std::span<const Rendering::Submesh> submeshes = mesh.GetSubmeshes();
        _posed = Rendering::Mesh::Create(mesh.GetMeshData(), {submeshes.begin(), submeshes.end()});
        _above = above;
        _joints.clear();
        return _posed != nullptr;
    }

    bool SkinnedMesh::Prepare(Rendering::MeshRenderer &renderer)
    {
        const std::shared_ptr<Rendering::Mesh> &mesh = renderer.GetMesh();
        const Positionable *const place = GetGameObject().GetPositionable();
        if (!_skin || !IsActive() || !place || mesh->GetSkinWeights().empty())
        {
            Release(&renderer);
            return false;
        }
        const std::shared_ptr<GameObject> above = _above.lock();
        if (_mesh != mesh || _meshVersion != mesh->GetVersion() || _boundSkin != _skin ||
            _parent.lock() != GetGameObject().GetParent() ||
            (_bound && (!above || !IsUnder(GetGameObject(), above.get()) || mesh->GetSkinJointCount() > _bones.size())))
        {
            Release(&renderer);
            _bound = Bind(*mesh);
            _mesh = mesh;
            _meshVersion = mesh->GetVersion();
            _boundSkin = _skin;
            _parent = GetGameObject().GetParent();
        }
        if (!_bound)
        {
            return false;
        }
        if (renderer.GetDeformedMesh() != _posed)
        {
            if (renderer.GetDeformedMesh())
            {
                return false; // a SoftBody's
            }
            renderer.SetDeformedMesh(_posed);
        }

        // Its MeshRenderer moves the vertices by its own place, so that comes off here
        const Positionable::Matrix4 toMesh = place->GetWorldToLocalMatrix();
        const std::vector<Skin::Joint> &joints = _skin->GetJoints();
        _next.resize(joints.size());
        for (std::size_t i = 0; i < joints.size(); ++i)
        {
            const std::shared_ptr<GameObject> bone = _bones[i].lock();
            if (!bone || !bone->GetPositionable())
            {
                _next[i] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; // what follows it stays where the file has it
                continue;
            }
            const Positionable::Matrix4 matrix =
                toMesh * bone->GetPositionable()->GetWorldMatrix() * joints[i].inverseBindMatrix;
            for (std::size_t row = 0; row < 3; ++row)
            {
                for (std::size_t column = 0; column < 4; ++column)
                {
                    _next[i][row * 4 + column] = matrix(row, column);
                    if (!std::isfinite(matrix(row, column)))
                    {
                        return false; // an object scaled to nothing: the last pose stays
                    }
                }
            }
        }
        if (_next == _joints)
        {
            return false;
        }
        std::swap(_next, _joints);
        return true;
    }

    void SkinnedMesh::Pose(const std::span<IRenderable *const> renderables, Jobs::WorkerPool &workers)
    {
        std::vector<Piece> pieces;
        for (IRenderable *const renderable : renderables)
        {
            Rendering::MeshRenderer *const renderer = renderable->AsMeshRenderer();
            // A copy it still draws means that there was a SkinnedMesh, or a SoftBody, which looks after its own
            if (!renderer || !renderer->GetMesh() || (renderer->GetMesh()->GetSkinWeights().empty() && !renderer->GetDeformedMesh()))
            {
                continue;
            }
            auto *const skinned = renderer->GetGameObject().GetComponent<SkinnedMesh>();
            if (!skinned || !skinned->Prepare(*renderer))
            {
                continue;
            }
            const std::size_t count = skinned->_mesh->GetVertices().size();
            for (std::size_t begin = 0; begin < count; begin += kPiece)
            {
                pieces.push_back({skinned->_mesh.get(), skinned->_joints, skinned->_posed.get(), begin,
                                  std::min(begin + kPiece, count), {}});
            }
        }
        workers.ParallelFor(pieces.size(), 1, [&](const Jobs::JobRange &range)
        {
            for (std::size_t i = range.begin; i < range.end; ++i)
            {
                Piece &piece = pieces[i];
                piece.bounds = SkinVertices(piece.source->GetVertices(), piece.source->GetSkinWeights(), piece.joints,
                                            piece.target->EditVertices(), piece.begin, piece.end);
            }
        });
        for (std::size_t i = 0; i < pieces.size();)
        {
            BoundingBox bounds = pieces[i].bounds;
            Rendering::Mesh *const target = pieces[i].target;
            for (++i; i < pieces.size() && pieces[i].target == target; ++i)
            {
                const BoundingBox &other = pieces[i].bounds;
                bounds.min = Math::Vector3(std::min(bounds.min.x, other.min.x), std::min(bounds.min.y, other.min.y),
                                           std::min(bounds.min.z, other.min.z));
                bounds.max = Math::Vector3(std::max(bounds.max.x, other.max.x), std::max(bounds.max.y, other.max.y),
                                           std::max(bounds.max.z, other.max.z));
            }
            target->VerticesMoved(bounds);
        }
    }
#else
    void SkinnedMesh::Pose(std::span<IRenderable *const>, Jobs::WorkerPool &) {}
#endif
}

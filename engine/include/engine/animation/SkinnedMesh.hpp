#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "engine/animation/Skin.hpp"
#include "engine/animation/Skinning.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine
{
    class IRenderable;
}

namespace N2Engine::Rendering
{
    class MeshRenderer;
}

namespace N2Engine::Animation
{
    /**
     * Makes the mesh of the MeshRenderer on its object follow a skeleton (docs/animation.html#skinning): the objects that have
     * the names and places of its skin's joints, under the nearest object above that has them. Model::Instantiate adds one for
     * every mesh that the file binds to a skin.
     *
     * The mesh is bent when the scene is drawn, so whatever moved the bones by then counts, also a script in LateUpdate or a
     * person in the editor. The MeshRenderer draws a copy (SetDeformedMesh), so its bounds, culling and picking follow the pose.
     * Where the object itself is does not matter, as in glTF: only the bones do.
     *
     * Without the module (N2ENGINE_USE_ANIMATION) the mesh stays as the file has it.
     */
    class SkinnedMesh final : public SerializableComponent
    {
    public:
        explicit SkinnedMesh(GameObject &gameObject);

        [[nodiscard]] std::string GetTypeName() const override;
        void OnDestroy() override;

        [[nodiscard]] const std::shared_ptr<Skin> &GetSkin() const { return _skin; }
        void SetSkin(std::shared_ptr<Skin> skin) { _skin = std::move(skin); }

        /// Bends the meshes of those of `renderables` that have a SkinnedMesh beside them, where a bone has moved since the last
        /// time. Scene::Render calls it, on the main thread.
        static void Pose(std::span<IRenderable *const> renderables, Jobs::WorkerPool &workers = Jobs::WorkerPool::Shared());

        static constexpr bool IsSingleton = true;

    private:
        /// Gets the bones' matrices; false when there is nothing to do
        [[nodiscard]] bool Prepare(Rendering::MeshRenderer &renderer);
        /// Finds the bones and makes the copy; false, with a warning, when that is not possible
        [[nodiscard]] bool Bind(const Rendering::Mesh &mesh);
        /// Lets the MeshRenderer draw its own mesh again
        void Release(Rendering::MeshRenderer *renderer);

        std::shared_ptr<Skin> _skin;

        // What it was bound to. A new one of any of them binds it anew.
        std::shared_ptr<Rendering::Mesh> _mesh;
        std::uint64_t _meshVersion = 0;
        std::shared_ptr<Skin> _boundSkin;
        std::weak_ptr<GameObject> _parent;
        std::weak_ptr<GameObject> _above; // the object under which the bones are
        bool _bound = false;              // false with the others set: it was tried, and warned about

        std::vector<std::weak_ptr<GameObject>> _bones; // for each joint
        std::vector<JointMatrix> _joints;
        std::vector<JointMatrix> _next;
        std::shared_ptr<Rendering::Mesh> _posed;
    };
}

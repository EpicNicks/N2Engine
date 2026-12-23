#pragma once

#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <math/Vector3.hpp>

#include "engine/navigation/NavMesh.hpp"
#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine
{
    class Scene;
}

namespace N2Engine::AI
{
    /// What a NavMeshSurface takes for ground and walls
    enum class NavMeshSource
    {
        Both,
        Meshes,    ///< the meshes of MeshRenderers
        Colliders, ///< boxes, spheres and capsules that are not triggers
    };
    N2_SERIALIZE_ENUM(NavMeshSource, {
                      { NavMeshSource::Both, "Both" },
                      { NavMeshSource::Meshes, "Meshes" },
                      { NavMeshSource::Colliders, "Colliders" }
                      })

    /// Triangles in the world that a NavMesh is baked from
    struct NavMeshGeometry
    {
        std::vector<Math::Vector3> vertices;
        std::vector<std::uint32_t> indices;
    };

    /**
     * Where agents of one size can walk in this scene (issue #563, docs/navigation.html). It takes what stands still: the
     * active objects' meshes and colliders, without those on or under an object that moves (a Rigidbody that is not Static, a
     * CharacterController, a NavAgent).
     *
     * With `navMesh` it uses that file, baked in the editor or by a tool. Without, it bakes by itself at the first question
     * or the first tick. Bake() does it again, for a level that a script builds or changes.
     */
    class NavMeshSurface final : public SerializableComponent
    {
    public:
        explicit NavMeshSurface(GameObject &gameObject);
        ~NavMeshSurface() override;

        [[nodiscard]] std::string GetTypeName() const override { return "NavMeshSurface"; }

        void OnAttach() override;
        void OnFixedUpdate() override;
        void OnDestroy() override;

        /// The triangles a bake would take now. Works in a scene opened for editing too.
        [[nodiscard]] NavMeshGeometry CollectGeometry() const;
        /// Bakes what stands in the scene now and gives the mesh back; this surface goes on with the one it has
        [[nodiscard]] std::expected<std::shared_ptr<NavMesh>, std::string> BakeMesh() const;
        /// Bakes what stands in the scene now and uses it from here on. An error, and the mesh stays what it was, when there
        /// is nothing to walk on. The file in `navMesh` is not written.
        std::expected<void, std::string> Bake();
        /// The mesh in use, which may bake it first; null when there is none
        [[nodiscard]] std::shared_ptr<const NavMesh> GetMesh();

        void SetNavMesh(std::shared_ptr<NavMesh> mesh);
        [[nodiscard]] const std::shared_ptr<NavMesh> &GetNavMesh() const { return _navMesh; }
        [[nodiscard]] NavMeshSettings GetSettings() const;

        /// The surfaces of a scene that are active, in the order they came
        [[nodiscard]] static std::vector<NavMeshSurface *> In(const Scene &scene);

        // Settings, all saved with the scene

        float agentRadius = 0.5f;
        float agentHeight = 2.0f;
        float maxSlope = 45.0f;
        float maxStep = 0.4f;
        float cellSize = 0.0f;
        float minArea = 2.0f;
        NavMeshSource source = NavMeshSource::Both;
        int layerMask = -1;
        /// Half the size of the box around this object that is baked, along the world's axes; 0 on an axis: all of it
        Math::Vector3 area{0.0f, 0.0f, 0.0f};

    protected:
        void OnEditorFieldsChanged(std::span<const std::string> changed) override;

    private:
        std::shared_ptr<NavMesh> _navMesh;
        std::shared_ptr<NavMesh> _baked;
        bool _tried = false; ///< a bake by itself, once
        bool _listed = false;
    };

    // What the scene's surfaces answer. With several, the one with ground nearest to the first point does.

    /// The mesh of the surface nearest to `point`, within `reach`; null when none is
    [[nodiscard]] std::shared_ptr<const NavMesh> MeshAt(const Scene &scene, const Math::Vector3 &point,
                                                        float reach = NavMesh::kReach);
}

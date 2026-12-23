#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <renderer/common/Renderer.hpp>
#include <renderer/common/RenderState.hpp>
#include <renderer/common/RenderTypes.hpp>

#include "engine/Camera.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshDrawing.hpp"

namespace N2Engine::Rendering
{
    class MeshRenderer;

    /// Which opaque MeshRenderers may share a draw call (docs/meshes.html#batching)
    enum class MeshBatching : std::uint8_t
    {
        Off,  ///< every one draws itself
        Runs, ///< those next to each other in the hierarchy's order: the order nothing can see changing (the default)
        Any   ///< all that draw the same mesh with the same materials, wherever they are: the Opaque queue's order is given up
    };

    /// What the MeshRenderers of one frame cost: counted over every Scene::Render of the frame
    struct MeshPassStats
    {
        /// MeshRenderer components drawn, in either queue
        std::uint32_t meshes = 0;
        /// Left out because nothing of them is in the camera's view
        std::uint32_t culled = 0;
        /// Batches: groups drawn as instances of one mesh
        std::uint32_t batches = 0;
        /// MeshRenderers drawn inside those batches
        std::uint32_t batched = 0;
    };

    /**
     * The MeshRenderers of one Scene::Render: leaves out those outside the camera's view, and draws the opaque ones that show
     * the same mesh with the same materials as instances of one draw (IRenderer::DrawMeshInstanced) instead of one by one.
     *
     * One per Scene: it holds shares of the GPU resources its batches draw with, so that they outlive any one component.
     * Render-only: nothing here touches simulation state.
     */
    class MeshPass
    {
    public:
        MeshPass() = default;
        ~MeshPass();
        MeshPass(const MeshPass &) = delete;
        MeshPass &operator=(const MeshPass &) = delete;

        /// Starts a Scene::Render on `renderer`, seen from `camera`
        void Begin(Renderer::Common::IRenderer &renderer, const Camera &camera);
        /// Whether to draw `mesh` in this Scene::Render at all. Counts it, so once for each
        [[nodiscard]] bool Admit(const MeshRenderer &mesh);

        /// The Opaque queue, in its order: takes `mesh` to be drawn by a later Submit or by Finish
        void Submit(MeshRenderer &mesh);
        /// Before another renderable of the Opaque queue draws itself: draws what must come before it
        void BeforeOther();
        /// Draws what is left of the Opaque queue
        void Finish();

        /// Gives up the GPU resources, calling the renderer only when `callRenderer` and it still exists
        void Release(bool callRenderer);

        /// Runs by default. One setting for the program (Lua: Graphics.SetMeshBatching)
        static void SetBatching(MeshBatching batching);
        [[nodiscard]] static MeshBatching GetBatching();
        /// Whether what is out of view is left out (true by default). Off is for comparing
        static void SetCulling(bool enabled);
        [[nodiscard]] static bool IsCulling();

        /// Fewer alike than this are drawn one by one: a draw call each costs less than another pipeline and instance buffer
        static constexpr std::size_t MinInstances = 8;

        /// The counts of the latest frame drawn on `renderer` (Graphics.GetFrameStats in Lua). Zeros for another renderer
        [[nodiscard]] static MeshPassStats GetFrameStats(const Renderer::Common::IRenderer *renderer);

    private:
        /// What a batch draws: the mesh and each submesh's material (null for the default one), by address
        struct Look
        {
            const Mesh *mesh = nullptr;
            std::vector<const Material *> materials;
            friend bool operator==(const Look &, const Look &) = default;
        };
        struct LookHash
        {
            [[nodiscard]] std::size_t operator()(const Look &look) const;
        };
        /// The GPU shares of a look, kept while it is drawn now and then
        struct Kept
        {
            std::weak_ptr<const Mesh> mesh; // expired: the address in the key is, or was, another mesh's
            std::vector<std::weak_ptr<const Material>> materials;
            MeshDrawing::DrawResources resources;
            std::uint64_t lastUsed = 0;
        };

        static void Describe(const MeshRenderer &mesh, Look &look);
        void Draw(const std::vector<MeshRenderer *> &alike);
        MeshDrawing::DrawResources &ResourcesOf(const MeshRenderer &mesh);
        void DropUnused();

        Renderer::Common::IRenderer *_renderer = nullptr;
        Frustum _frustum{};
        MeshBatching _batching = MeshBatching::Runs; // of this pass
        bool _culling = true;
        std::uint64_t _pass = 0;

        std::vector<std::vector<MeshRenderer *>> _groups; // only the first _groupCount are in use: the others keep their memory
        std::size_t _groupCount = 0;
        std::unordered_map<Look, std::size_t, LookHash> _groupOf; // with Any
        Look _look;                                               // for lookups, so they allocate nothing

        std::unordered_map<Look, Kept, LookHash> _kept;
        std::vector<Renderer::Common::MeshInstance> _instances;
        std::vector<Renderer::Common::MeshInstance> _mirrored;
    };
}

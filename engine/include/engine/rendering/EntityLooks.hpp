#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <renderer/common/RenderTypes.hpp>
#include <renderer/common/Renderer.hpp>

#include "engine/Camera.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshDrawing.hpp"

namespace N2Engine::Rendering
{
    /// What the entities with a Look cost in one frame: counted over every Scene::Render of the frame
    struct EntityLookStats
    {
        std::uint32_t entities = 0; ///< drawn
        std::uint32_t culled = 0;   ///< left out because nothing of them is in the camera's view
        std::uint32_t batches = 0;  ///< groups that look the same, each drawn as instances of one mesh
    };

    /**
     * Draws the entities of one Scene::Render that have a Position and a Look (docs/entities.html#look): those that look the
     * same as instances of one draw for each submesh. The instances are built on the shared WorkerPool.
     *
     * One per Scene: it keeps the assets of a look and shares of their GPU resources while it is drawn now and then.
     * Render-only: it reads the store and changes nothing in it.
     */
    class EntityLooks
    {
    public:
        EntityLooks() = default;
        ~EntityLooks();
        EntityLooks(const EntityLooks &) = delete;
        EntityLooks &operator=(const EntityLooks &) = delete;

        /// A look with submeshes in the Transparent queue: one entry there
        struct Blended
        {
            std::size_t look;
            float depth; ///< how far in front of the camera its entities are, halfway between the nearest and the farthest
        };

        /// Gathers what `camera` sees of `entities`, for the calls below
        void Begin(Renderer::Common::IRenderer &renderer, const Camera &camera, const ECS::Entities &entities);
        /// Instead of Begin for a scene without entities, so that the frame's counts are zeros
        static void BeginWithout(const Renderer::Common::IRenderer &renderer);
        /// Draws the submeshes that belong in the Opaque queue
        void DrawOpaque();
        [[nodiscard]] const std::vector<Blended> &GetBlended() const { return _blended; }
        /// Draws the blended submeshes of one entry, its entities back to front
        void DrawBlended(const Blended &entry);

        /// Gives up the assets and GPU resources, calling the renderer only when `callRenderer` and it still exists
        void Release(bool callRenderer);

        /// The counts of the latest frame drawn on `renderer` (Graphics.GetFrameStats in Lua). Zeros for another renderer
        [[nodiscard]] static EntityLookStats GetFrameStats(const Renderer::Common::IRenderer *renderer);

    private:
        struct LookHash
        {
            [[nodiscard]] std::size_t operator()(const ECS::Look &look) const;
        };
        struct Kept
        {
            std::shared_ptr<Mesh> mesh;
            std::vector<std::shared_ptr<Material>> materials;
            MeshDrawing::DrawResources resources;
            std::uint64_t lastUsed = 0;
            bool warned = false;
            // Of this pass
            float centre[3] = {};
            float half[3] = {};
            bool mayCull = true;
            bool opaque = false;
            bool blended = false;
            std::size_t first = 0;      // of its instances in _instances
            std::size_t counts[2] = {}; // those, and the mirrored ones after them
        };
        /// A look that some entity of a chunk has
        struct Local
        {
            const ECS::Look *look = nullptr;
            Kept *kept = nullptr;
            std::size_t counts[2] = {};
            std::size_t next[2] = {}; // where in _instances its next one goes
        };
        /// The work on one chunk. Kept between frames for its memory
        struct Piece
        {
            std::vector<Local> looks;
            std::vector<std::uint32_t> lookOf; // each entity's
            std::vector<Renderer::Common::MeshInstance> instances; // of those in view
            std::vector<std::uint32_t> of;                         // each instance's look, times 2, plus 1 when mirrored
            std::uint32_t culled = 0;
        };

        void Prepare(const ECS::Look &look, Kept &kept);
        void Warn(Kept &kept, const std::string &why);
        void SortBackToFront(std::size_t first, std::size_t count);
        void Draw(Kept &kept, RenderQueue queue);
        void DropUnused();
        [[nodiscard]] float DepthOf(const Renderer::Common::MeshInstance &instance) const;

        Renderer::Common::IRenderer *_renderer = nullptr;
        std::uint64_t _pass = 0;
        float _towards[4] = {}; // a point's depth in front of the camera
        std::unordered_map<ECS::Look, Kept, LookHash> _kept;
        std::vector<Kept *> _drawn; // this pass's looks, in the store's order
        std::vector<Blended> _blended;
        std::vector<Piece> _pieces;
        std::vector<Renderer::Common::MeshInstance> _instances;
        std::vector<Renderer::Common::MeshInstance> _sorted;
        std::vector<std::pair<float, std::uint32_t>> _depths;
    };
}

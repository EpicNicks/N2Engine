#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <math/UUID.hpp>
#include <renderer/common/Renderer.hpp>

#include "engine/Camera.hpp"
#include "engine/common/UUIDHash.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/SpriteBatcher.hpp"
#include "engine/rendering/Texture.hpp"

namespace N2Engine::Rendering
{
    /// The entities with a Sprite in one frame: counted over every Scene::Render of the frame
    struct EntitySpriteStats
    {
        std::uint32_t drawn = 0;
        std::uint32_t culled = 0; ///< left out because nothing of them is in the camera's view
    };

    /**
     * Draws the entities of one Scene::Render that have a Position and a Sprite (docs/entities.html#sprite), among the other
     * things of the Transparent queue: by sorting order, then back to front, then by texture, then in the store's order. What
     * comes in a row with one texture is one draw of the scene's SpriteBatcher. The vertices are made on the shared WorkerPool.
     *
     * One per Scene: it keeps the textures while they are drawn now and then. Render-only: it changes nothing in the store.
     */
    class EntitySprites
    {
    public:
        /// Gathers and sorts what `camera` sees of `entities`, for the calls below
        void Begin(const Renderer::Common::IRenderer &renderer, const Camera &camera, const ECS::Entities &entities);
        /// Instead of Begin for a scene without entities, so that the frame's counts are zeros
        static void BeginWithout(const Renderer::Common::IRenderer &renderer);
        /// Draws those that come before something else of the Transparent queue and are not drawn yet. One with the same order
        /// and depth comes after it.
        void DrawBefore(SpriteBatcher &batcher, int sortKey, float depth);
        /// Draws those that are left
        void DrawRest(SpriteBatcher &batcher);

        /// The counts of the latest frame drawn on `renderer` (Graphics.GetFrameStats in Lua). Zeros for another renderer
        [[nodiscard]] static EntitySpriteStats GetFrameStats(const Renderer::Common::IRenderer *renderer);

    private:
        struct Kept
        {
            std::shared_ptr<Texture> texture;
            std::uint64_t lastUsed = 0;
            bool warned = false;
            std::uint32_t index = 0; // in _textures, this pass
        };
        /// One sprite in the world: its lower left corner, and the way to the others
        struct Shape
        {
            float corner[3];
            float right[3];
            float up[3];
            float uv[2];
            float uvSize[2];
            float color[4];
        };
        /// What it is sorted by. `place` is the order and the depth as one number that rises in the order of drawing
        struct Item
        {
            std::uint64_t place;
            std::uint32_t look;   // the texture's index, times 4, plus 2 when additive, plus 1 for a circle
            std::uint32_t sprite; // in _shapes, which is in the store's order
        };
        /// The work on one chunk. Kept between frames for its memory
        struct Piece
        {
            std::vector<const Math::UUID *> textures;
            std::vector<std::uint32_t> indices; // of those textures in _textures
            std::vector<Shape> shapes;
            std::vector<Item> items;
            std::uint32_t culled = 0;
            std::size_t first = 0;
        };

        [[nodiscard]] static std::uint64_t PlaceOf(int sortKey, float depth);
        void Prepare(const Math::UUID &uuid, Kept &kept);
        void DrawUpTo(SpriteBatcher &batcher, std::size_t end);
        void DrawRun(SpriteBatcher &batcher, std::size_t first, std::size_t end, std::size_t vertices, std::size_t indices);

        const Renderer::Common::IRenderer *_renderer = nullptr;
        std::uint64_t _pass = 0;
        std::unordered_map<Math::UUID, Kept, UUIDHash> _kept;
        std::vector<const Kept *> _textures; // of this pass
        std::vector<Piece> _pieces;
        std::vector<Shape> _shapes;
        std::vector<Item> _items;
        std::size_t _next = 0;           // the first item that is not drawn yet
        std::shared_ptr<Material> _look; // what a batch is drawn with, for the batcher to copy
    };
}

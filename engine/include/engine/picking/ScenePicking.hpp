#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

#include <math/Matrix.hpp>
#include <math/Ray.hpp>
#include <math/Vector3.hpp>

#include "engine/Camera.hpp" // BoundingBox

namespace N2Engine
{
    class GameObject;
    class Scene;
}

namespace N2Engine::Rendering
{
    class Mesh;
}

namespace N2Engine::Picking
{
    /**
     * Picking on the CPU, from a world-space ray, with no physics and no GPU: it works on a scene that was loaded
     * and never attached (the editor's edit mode, where no physics body exists yet) and on a headless host.
     *
     * What can be picked, per object (its renderables are what is drawn):
     * - Each active IRenderable with world bounds (IRenderable::GetWorldBounds) is a candidate. The ray is tested
     *   against the boxes, nearest first, then against the exact shape, so a ray passing through the empty corner
     *   of a box misses: triangles for a mesh (MeshRenderer and the built-in shapes, both sides), the laid-out
     *   rectangle for text, and, for a world-space canvas, the topmost graphic under the ray (the picked object is
     *   that graphic's, not the canvas's; a ray through an empty part of the canvas goes on to what is behind).
     *   A renderable of another kind is picked by its box.
     * - An object with a transform (a Positionable) and no shape of its own (an empty GameObject, a light, a
     *   camera, text with no text) is picked by a small sphere (PickSphereRadius) around its position,
     *   so it can be selected. Not a UI object (a canvas, or anything with a RectTransform): it has its rect. An object without a transform has no place in the world and is never picked.
     * - Inactive objects, and renderables whose component is disabled, are skipped unless includeInactive is set.
     *   Graphics inside a canvas follow the canvas's layout, which skips inactive objects either way.
     * - Screen-space overlay canvases are not part of the world: nothing of them is picked, unless
     *   PickOptions::overlayInWorld has a size. Then they are picked where the editor view draws them
     *   (UI::UISystem::RenderOverlayInWorld): laid out together by UI::UISystem::CollectGraphics for a screen of that
     *   size, one pixel to one world unit, the screen's bottom-left corner at the origin, in the z = 0 plane. They
     *   follow the world canvas rule: the topmost graphic under the ray, in draw order across all of them (sortOrder
     *   first), and an empty part lets the ray through. Their place in hierarchy order is the first overlay canvas's.
     * The nearest exact hit wins; on a tie, the object earlier in hierarchy order.
     */
    inline constexpr float PickSphereRadius = 0.25f;

    struct PickOptions
    {
        /// Also pick objects that are inactive (or inactive in the hierarchy) and renderables that are disabled
        bool includeInactive = false;
        /// Hits farther along the ray than this are ignored
        float maxDistance = std::numeric_limits<float>::infinity();
        /// The editor view's UI (see above): the screen size the overlay canvases are laid out for and drawn in the
        /// world at. None when either side is 0 or less, the default: overlay canvases are never picked.
        Vector2i overlayInWorld{0, 0};
    };

    struct PickHit
    {
        /// The object picked, or nullptr for a miss
        GameObject *gameObject = nullptr;
        /// Where the ray meets it, in the world
        Math::Vector3 point{0.0f, 0.0f, 0.0f};
        /// From the ray's origin to the point, in units of the ray's direction (world units for a unit direction)
        float distance = 0.0f;
        /// The unit normal of the surface at the point, in the world, turned to face the ray's origin (against the
        /// ray's direction): the flat normal of the triangle hit (a mesh, a text rectangle), the face of the box a
        /// shape picked by its box was entered through, the outward normal of a pick sphere, a world canvas's plane.
        /// The ray's direction reversed when the ray starts inside a box or a pick sphere; (0, 0, 0) for a miss.
        Math::Vector3 normal{0.0f, 0.0f, 0.0f};
    };

    /// The nearest object under `ray` in the scene's hierarchy (see above); gameObject is nullptr for none
    [[nodiscard]] PickHit PickGameObject(const Scene &scene, const Math::Ray &ray, const PickOptions &options = {});

    /// The most hits PickGameObjects answers
    inline constexpr std::size_t MaxPickHits = 64;

    /**
     * Every object under `ray`, nearest first, each object once with its nearest hit, at most min(maxHits,
     * MaxPickHits) of them (none for 0). The rules of what is hit are PickGameObject's, and so is the order: by
     * distance, then hierarchy order, and the graphics of one canvas under the ray (all at the same distance) topmost
     * first. Where a canvas's topmost graphic covers others, those are listed too (behind it, in the order drawn
     * from the top down), so the first hit is always PickGameObject's. Every candidate the ray reaches is tested
     * exactly, so this costs more than PickGameObject on a large scene.
     */
    [[nodiscard]] std::vector<PickHit> PickGameObjects(const Scene &scene, const Math::Ray &ray, std::size_t maxHits,
                                                       const PickOptions &options = {});

    /**
     * The layouts of world-space canvases, kept for the calls that are given the same cache. Laying a canvas out is
     * the costly part of asking about its bounds, and every UI element under a canvas needs the layout of its
     * canvas: share one LayoutCache between the GetGameObjectBounds calls of one request so each canvas is laid
     * out once, not once per object. PickGameObject uses one of its own for each pick.
     *
     * A cache made for the editor view's UI (the scene and an overlay size, as PickOptions::overlayInWorld) also lays
     * out that scene's screen-space overlay canvases once, for that size, so GetGameObjectBounds measures their
     * elements where the editor view draws them.
     *
     * A cache is only right while the scene does not change (no object added, moved, resized or switched, no
     * component changed): make one per request and drop it after. A new one is always empty.
     */
    class LayoutCache
    {
    public:
        LayoutCache();
        /// With the editor view's UI of `scene` at `overlayInWorld` (none when either side is 0 or less)
        LayoutCache(const Scene &scene, const Vector2i &overlayInWorld);
        ~LayoutCache();
        LayoutCache(const LayoutCache &) = delete;
        LayoutCache &operator=(const LayoutCache &) = delete;

    private:
        struct Impl;
        friend struct LayoutCacheAccess;
        std::unique_ptr<Impl> _impl;
    };

    /// Counters of the work picking does, so a test can tell an acceleration structure that stopped pruning (or a
    /// cache that stopped sharing) from one that works. Plain integers: picking is on the main thread.
    struct PickStats
    {
        /// BVH nodes the mesh ray tests looked at
        std::uint64_t bvhNodesVisited = 0;
        /// Triangles the BVH walks tested exactly
        std::uint64_t bvhTrianglesTested = 0;
        /// World canvases laid out for a pick or a bounds request (a LayoutCache hit is not one)
        std::uint64_t canvasLayouts = 0;
    };
    [[nodiscard]] PickStats &GetPickStats();

    /**
     * The box, in world space, around an object for a selection box and "frame selected": the union of the
     * GetWorldBounds of the renderables on the object and on everything under it, plus the rect of each UI element
     * of a world-space canvas, and, with a LayoutCache made for the editor view's UI, of each element of an overlay
     * canvas where that view draws it (an overlay root canvas object: the whole screen rect). Inactive descendants
     * (and their subtrees) don't count, and the object itself counts even when it is inactive, as it is the one
     * asked about. With no such bounds, a box around the object's own
     * pick sphere; nullopt for an object without a transform and without bounds below it.
     */
    [[nodiscard]] std::optional<BoundingBox> GetGameObjectBounds(const GameObject &gameObject);
    /// The same, laying each canvas out at most once for every call given `cache` (see LayoutCache)
    [[nodiscard]] std::optional<BoundingBox> GetGameObjectBounds(const GameObject &gameObject, LayoutCache &cache);

    /// The pick sphere's box for an object at `position`
    [[nodiscard]] BoundingBox PickSphereBounds(const Math::Vector3 &position);

    // ==================== Ray tests (the pieces PickGameObject is made of) ====================
    // `ray.direction` need not be unit length: distances are in its units. A hit at the origin (the ray starts inside) is 0.

    /// The distance at which the ray enters the box (0 if it starts inside), within [0, maxDistance]
    [[nodiscard]] std::optional<float> RaycastBox(const Math::Ray &ray, const BoundingBox &box,
                                                  float maxDistance = std::numeric_limits<float>::infinity());

    /// The distance at which the ray enters the sphere (0 if it starts inside), within [0, maxDistance]
    [[nodiscard]] std::optional<float> RaycastSphere(const Math::Ray &ray, const Math::Vector3 &center, float radius,
                                                     float maxDistance = std::numeric_limits<float>::infinity());

    /**
     * The nearest triangle of the mesh, drawn with `model` (mesh space to world), under the ray, front or back
     * face. nullopt for a miss. It walks a bounding volume hierarchy of the mesh's triangles, built on the first
     * call for a mesh and kept with it (Mesh::GetCpuCache) until the mesh's data changes, so the cost of a pick is
     * about the log of the triangle count. The triangles are still tested in world space (no inverse of `model`, so a
     * flat or zero-scale model works), and the answer is exactly RaycastMeshLinear's.
     */
    [[nodiscard]] std::optional<float> RaycastMesh(const Rendering::Mesh &mesh, const Math::Matrix<float, 4, 4> &model,
                                                   const Math::Ray &ray,
                                                   float maxDistance = std::numeric_limits<float>::infinity());

    /// RaycastMesh by testing every triangle (of each submesh whose box the ray enters): the reference the BVH
    /// must agree with, and what the tests compare it to
    [[nodiscard]] std::optional<float> RaycastMeshLinear(const Rendering::Mesh &mesh,
                                                         const Math::Matrix<float, 4, 4> &model, const Math::Ray &ray,
                                                         float maxDistance = std::numeric_limits<float>::infinity());
}

#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <math/Matrix.hpp>
#include <math/Ray.hpp>
#include <math/Vector2.hpp>
#include <math/VectorN.hpp>
#include <renderer/common/Renderer.hpp>
#include <renderer/common/RenderState.hpp>

#include "engine/input/PointerDispatcher.hpp"
#include "engine/ui/Canvas.hpp"
#include "engine/ui/Rect.hpp"
#include "engine/ui/Transform2D.hpp"

namespace N2Engine
{
    class Camera;
    class GameObject;
    class Scene;
}

namespace N2Engine::UI
{
    class UIGraphic;

    /// One graphic of the UI pass, the rect it draws over and where that rect is on the canvas
    struct UIDrawItem
    {
        UIGraphic *graphic = nullptr;
        /// The object's resolved rect (RectTransform::GetRect): in canvas space, or, when `transform` is not the
        /// identity, in the space `transform` maps to the canvas
        Rect rect{};
        /// Issue #445: the overlap of the rects of the active RectMask objects above the graphic's object (nested masks
        /// intersect), in canvas space; nothing without a mask. The graphic draws, and is hit, only inside it. With a
        /// turned mask the region is `clipPolygon` and this is the box around it.
        std::optional<Rect> clip{};
        /// Issue #445: the rotation and scale of the object and its parents (RectTransform::GetLocalToCanvas)
        Transform2D transform{};
        /// Issue #445: the exact clip region (canvas space, counter-clockwise) when a mask above is turned against the
        /// canvas's axes, so no rect describes it; empty otherwise
        ConvexPolygon clipPolygon{};

        /// Whether a canvas point is on the graphic's rect as drawn, whatever the clip
        [[nodiscard]] bool Covers(const Math::Vector2 &point) const;
        /// Whether a canvas point hits this item: on its rect as drawn and inside its clip, if any
        [[nodiscard]] bool Hits(const Math::Vector2 &point) const;
        /// Whether any of it can show: a rect with area that no zero scale flattens, and with a clip, an overlap with area
        [[nodiscard]] bool IsVisible() const;
    };

    /// Where a ray crosses a world-space canvas's plane
    struct CanvasRayHit
    {
        /// Along the ray, in units of its direction's length (world units for a unit direction)
        float distance = 0.0f;
        /// The crossing point in canvas space (canvas units, y up, origin at the canvas rect's bottom-left)
        Math::Vector2 canvasPoint{0.0f, 0.0f};
    };

    /// A world-space canvas element under a ray: the object of the topmost raycast-target graphic there, its
    /// canvas, and where the ray crosses that canvas. gameObject is nullptr for no hit.
    struct WorldUIHit
    {
        GameObject *gameObject = nullptr;
        Canvas *canvas = nullptr;
        float distance = 0.0f;
        Math::Vector2 canvasPoint{0.0f, 0.0f};
    };

    /**
     * UI layout, drawing and hit testing, for screen-space overlay and world-space canvases. Stateless; everything is worked out from the
     * scene and the viewport each time, so it is deterministic and runs without a window or GPU.
     *
     * The viewport is the window size in window coordinates (Window::GetWindowDimensions, the cursor's space),
     * not the framebuffer, which is larger on high-DPI displays: the projection maps the canvas onto whatever
     * the framebuffer is. Application::Render passes Window::GetRenderDimensions instead, which is the
     * host's fixed render size when Window::SetRenderSize set one (the editor's viewport).
     *
     * Layout and order (CollectGraphics):
     * 1. Canvases are the active Canvas components on objects active in the hierarchy with no Canvas above
     *    them. They are stable-sorted by sortOrder, ascending (ties keep hierarchy order: depth first, roots in
     *    scene order).
     * 2. Each canvas's rect is (0, 0, width, height), or with a CanvasScaler (issue #445) that divided by its scale, in
     *    canvas units, with the scale in every item's transform. Its tree is walked depth first, parents before children,
     *    children in order, skipping inactive objects and their subtrees. An object's rect is its RectTransform
     *    resolved in its parent's rect (RectTransform::ResolveIn), or its parent's rect if it has none. The
     *    result is stored in the RectTransform (GetRect).
     * 3. Each object's active UIGraphic components are listed in component order, with the clip of the RectMask objects
     *    above it (issue #445: an active RectMask clips its object's descendants to its rect, nested ones to the overlap).
     * So later items draw on top: a later canvas, a later sibling, a child over its parent.
     *
     * World-space canvases (Canvas::GetRenderMode() == WorldSpace) are left out of the overlay layout, the UI
     * pass and the overlay hit test. Each one draws as a single item of the scene's Transparent queue
     * (Canvas::RenderInQueue calls RenderWorldCanvas), laid out the same way in its own rect (0, 0, size), and
     * is hit by the camera's ray (HitTestWorldCanvases, HitTestScreenPoint).
     */
    class UISystem
    {
    public:
        /// Whether this build has the UI module (N2ENGINE_USE_UI; docs/project-modules.html). Without it nothing is laid out,
        /// drawn or hit: CollectGraphics and CollectWorldCanvasGraphics are empty, so canvases draw nothing and the pointer
        /// passes through them to the world, and the UI components keep their data.
        [[nodiscard]] static bool IsInBuild();
        /// In a build without the UI module: logs, once per process, that `who` will draw nothing, naming the option. Does
        /// nothing in a build with it.
        static void WarnIfNotInBuild(std::string_view who);

        /// The screen's pixels per inch (of the viewport's pixels), which a CanvasScaler in ConstantPhysicalSize mode turns
        /// into a scale: the game's own value (SetScreenDpi) when it set one, else the platform's (SetPlatformScreenDpi),
        /// else 0, unknown, and each scaler uses its own fallbackScreenDpi. The game's value wins until it sets 0 (or
        /// anything that is not a positive finite number), which hands the choice back to the platform.
        static void SetScreenDpi(float dpi);
        /// The DPI in use: the game's, else the platform's, else 0
        [[nodiscard]] static float GetScreenDpi();
        /// What the platform host reports (IPlatformHost::ScreenDpi), set by Application::Tick once a frame; 0 when it
        /// reports none (issue #478)
        static void SetPlatformScreenDpi(float dpi);
        [[nodiscard]] static float GetPlatformScreenDpi();

        /// Lays out every screen-space overlay canvas in the scene for the viewport and returns its graphics in
        /// draw order. Empty for an empty viewport. World-space canvases are skipped.
        [[nodiscard]] static std::vector<UIDrawItem> CollectGraphics(const Scene &scene, const Vector2i &viewport);

        /**
         * The UI pass, run by Application::Render after Scene::Render. Sets the renderer's view to identity and
         * its projection to OverlayProjection(viewport), then draws each item of CollectGraphics with a rect
         * of positive size, in order, with OverlayState(). Does nothing (and leaves the view and projection
         * alone) if CollectGraphics finds no graphics.
         */
        static void Render(const Scene &scene, Renderer::Common::IRenderer *renderer, const Vector2i &viewport);

        /**
         * The editor view's UI pass: the screen-space overlay canvases laid out for a screen of `screenSize` (CollectGraphics,
         * so CanvasScalers apply), drawn flat in the world under the view and projection already set (the editor camera's),
         * one screen pixel to one world unit, the screen's bottom-left corner at the world origin and its top-right at
         * (width, height, 0), in the z = 0 plane, as Unity's scene view shows them. Drawn with WorldCanvasState, so scene geometry in
         * front hides them. Sets no renderer state; does nothing for an empty size or no graphics.
         */
        static void RenderOverlayInWorld(const Scene &scene, Renderer::Common::IRenderer *renderer,
                                         const Vector2i &screenSize);

        /// The topmost raycast-target graphic's object whose rect contains the point (canvas space: y up), or
        /// nullptr. Topmost is last in draw order; graphics with raycastTarget off are skipped, and so is a graphic
        /// whose RectMask clip (UIDrawItem::clip, issue #445) leaves the point out.
        [[nodiscard]] static GameObject* HitTest(const Scene &scene, const Math::Vector2 &canvasPoint,
                                                 const Vector2i &viewport);
        /// HitTest for a point in window coordinates (top-left origin, y down; Mouse::GetPosition). A point
        /// outside the viewport (0 <= x < width, 0 <= y < height) hits nothing.
        [[nodiscard]] static GameObject* HitTestWindowPoint(const Scene &scene, const Math::Vector2 &windowPoint,
                                                            const Vector2i &viewport);
        /// Window coordinates (y down) to canvas space (y up)
        [[nodiscard]] static Math::Vector2 WindowToCanvas(const Math::Vector2 &windowPoint, const Vector2i &viewport);

        /**
         * The hit provider Application installs on its PointerDispatcher (SetUIHitProvider): HitTestScreenPoint
         * on the current scene with the main camera, the window's size and the application dispatcher's pick
         * mask; nullptr when no scene is loaded or there is no window.
         */
        [[nodiscard]] static Input::PointerDispatcher::HitProvider MakeApplicationHitProvider();

        // ===== World-space canvases =====

        /// The state a world canvas's graphics draw with (what Scene::Render's Transparent queue state becomes in
        /// Canvas::RenderInQueue): depth-tested, so opaque geometry in front hides them; no depth write, so the
        /// canvas's own graphics, all in one plane, cover each other in hierarchy order; culling off; blended
        [[nodiscard]] static constexpr Renderer::Common::RenderState WorldCanvasState()
        {
            Renderer::Common::RenderState state = Renderer::Common::RenderState::Transparent();
            state.cull = Renderer::Common::CullMode::None;
            return state;
        }

        /// Lays out one world-space root canvas in its rect (0, 0, Canvas::GetSize()) and returns its graphics in
        /// draw order (hierarchy order). Empty if it is not a world-space root canvas (Canvas::IsRootCanvas), or
        /// if it or its object is inactive.
        [[nodiscard]] static std::vector<UIDrawItem> CollectWorldCanvasGraphics(const Canvas &canvas);

        /**
         * Draws one world-space canvas, as its Canvas::RenderInQueue does: each item of
         * CollectWorldCanvasGraphics with a rect of positive size, in order, with `state` and the canvas's
         * GetCanvasToWorldMatrix, under the view and projection already set (the scene camera's). Sets no
         * renderer state.
         */
        static void RenderWorldCanvas(const Canvas &canvas, Renderer::Common::IRenderer *renderer,
                                      const Renderer::Common::RenderState &state);

        /**
         * Where `ray` crosses the plane of the canvas that `canvasToWorld` places (Canvas::GetCanvasToWorldMatrix),
         * from either side, at a distance in [0, maxDistance]. Nothing for a ray parallel to the plane (or
         * nearly), a crossing behind the ray's origin or beyond maxDistance, or a degenerate matrix (a zero scale).
         */
        [[nodiscard]] static std::optional<CanvasRayHit> RaycastCanvasPlane(
            const Math::Matrix<float, 4, 4> &canvasToWorld, const Math::Ray &ray,
            float maxDistance = std::numeric_limits<float>::infinity());

        /**
         * The world-space canvas element under a ray. For each active world-space root canvas whose plane the ray
         * crosses (RaycastCanvasPlane), the topmost raycast-target graphic whose rect contains the crossing point
         * (the last in draw order), as on an overlay canvas. Of those, the nearest along the ray wins; on a tie,
         * the later canvas in hierarchy order. Graphics outside the canvas rect can still be hit, as they still
         * draw.
         */
        [[nodiscard]] static WorldUIHit HitTestWorldCanvases(const Scene &scene, const Math::Ray &ray,
                                                             float maxDistance = std::numeric_limits<float>::infinity());

        /**
         * The whole UI hit test of a window point, in order:
         * 1. Screen-space overlay canvases (HitTestWindowPoint): their hit wins.
         * 2. Otherwise, with a camera, the nearest world-space canvas element along camera.ScreenPointToRay,
         *    between the near and far planes (HitTestWorldCanvases), unless a solid (non-trigger) physics
         *    collider on a layer in `physicsMask` is hit nearer along the same ray (Physics::Raycast::All with
         *    QueryTriggers::Ignore): then nullptr, so the dispatcher's world pick finds that collider.
         *    Trigger colliders never block, and neither does a collider the ray starts inside (a hit within
         *    StartInsideTolerance of the ray's origin, such as a player capsule around the camera). A collider
         *    less than BlockTolerance in front of the canvas (a wall it is mounted on) doesn't block it.
         *    A canvas crossed at distance 0 (on the near plane) is never blocked, and no query is made.
         * The blocking query goes to the application's physics backend (Application::Get3DPhysicsBackend), not
         * to `scene`; without a backend nothing blocks. Geometry without a collider never blocks: a canvas
         * hidden behind a mesh-only wall still takes clicks.
         * A point outside the viewport hits nothing.
         */
        [[nodiscard]] static GameObject* HitTestScreenPoint(const Scene &scene, const Camera *camera,
                                                            const Math::Vector2 &windowPoint,
                                                            const Vector2i &viewport, std::uint32_t physicsMask);

        /// A physics hit this close to the ray's origin (world units) is the ray starting inside a collider,
        /// which doesn't block a world canvas
        static constexpr float StartInsideTolerance = 1e-4f;
        /// A collider must be more than this (world units) in front of a world canvas to block it
        static constexpr float BlockTolerance = 1e-4f;

        /// Orthographic projection of canvas space onto the viewport: x 0..width, y 0..height (y up), z -1..1.
        /// Row-major, like Camera's matrices.
        [[nodiscard]] static Math::Matrix<float, 4, 4> OverlayProjection(const Vector2i &viewport);

        /// The state every UI draw gets: no depth test or depth write (UI is drawn over the scene in order),
        /// culling off, blending on
        [[nodiscard]] static constexpr Renderer::Common::RenderState OverlayState()
        {
            Renderer::Common::RenderState state;
            state.depthTest = false;
            state.depthWrite = false;
            state.cull = Renderer::Common::CullMode::None;
            state.blend = true;
            return state;
        }

        /**
         * A new root object for a canvas: on the UI layer, with a Canvas in `renderMode` (a screen-space overlay
         * by default). A WorldSpace one also gets a Positionable scaled to 0.01 (a canvas unit is a hundredth of
         * a world unit, as on Unity's usual world canvas) and a RectTransform (Unity's default 100 x 100 canvas
         * units, so 1 x 1 world units).
         */
        static std::shared_ptr<GameObject> CreateCanvas(
            const std::string &name = "Canvas", CanvasRenderMode renderMode = CanvasRenderMode::ScreenSpaceOverlay);
        /// A new UI element: on the UI layer, with a RectTransform (Unity's defaults: a 100x100 box at the
        /// parent's centre). Parent it under a canvas or another element.
        static std::shared_ptr<GameObject> CreateElement(const std::string &name = "UIElement");
        /// A new text element: CreateElement with a UIText showing `text` (the default settings: 24 px,
        /// white, top-left, wrapped to the rect, not a raycast target)
        static std::shared_ptr<GameObject> CreateText(const std::string &name = "Text", const std::string &text = "");
        /// A new button: CreateElement sized 160x40 with a white Image (the raycast target and the tinted
        /// graphic) and a Button, and a child "Label" (CreateText, stretched over the button, centred both ways,
        /// 20 px, dark grey) showing `label`. Parent it under a canvas or another element.
        static std::shared_ptr<GameObject> CreateButton(const std::string &name = "Button",
                                                        const std::string &label = "Button");
        /**
         * A new scroll view (issue #445): CreateElement sized 300 x 200 with a dark translucent Image (what the pointer
         * hits between items), a RectMask and a ScrollView, and children:
         * - "Content", the ScrollView's content: pinned to the top-left (pivot (0, 1)); 400 high when vertical, else
         *   stretched to the view's height; 600 wide when horizontal, else stretched to its width. Put the items in it.
         * - with `vertical`, "Scrollbar Vertical" (a 10-unit grey track on the right edge) with a "Handle" Image, the
         *   ScrollView's verticalScrollbar; with `horizontal`, "Scrollbar Horizontal" along the bottom likewise.
         */
        static std::shared_ptr<GameObject> CreateScrollView(const std::string &name = "ScrollView", bool vertical = true,
                                                            bool horizontal = false);
        /**
         * A new slider (issue #445): CreateElement sized 160 x 20 with a dark grey Image (the bar, what the pointer hits)
         * and a Slider (0..1, left to right), and children "Fill" (a light Image the slider anchors up to the value) and
         * "Handle" (a white Image 16 wide, anchored at the value, the full height of the bar).
         */
        static std::shared_ptr<GameObject> CreateSlider(const std::string &name = "Slider");

        /// Whether `object` is `ancestor` or below it in the hierarchy (false for nullptr)
        [[nodiscard]] static bool IsSelfOrBelow(const GameObject *object, const GameObject &ancestor);
        /// The active root canvases of the scene: the screen-space overlay ones in draw order (sortOrder, then
        /// hierarchy order), then the world-space ones in hierarchy order
        [[nodiscard]] static std::vector<Canvas *> RootCanvases(const Scene &scene);
        /// The root canvas (Canvas::IsRootCanvas) on or above an object, or nullptr
        [[nodiscard]] static const Canvas *RootCanvasOf(const GameObject &gameObject);
    };
}

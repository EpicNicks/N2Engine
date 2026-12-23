#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <renderer/common/IMaterial.hpp>
#include <renderer/common/IMesh.hpp>
#include <renderer/common/RenderTypes.hpp>
#include <renderer/common/Renderer.hpp>

#include "engine/IRenderable.hpp"
#include "engine/common/Color.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/rendering/GpuCache.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshDrawing.hpp"
#include "engine/rendering/RenderCamera.hpp"
#include "engine/rendering/Texture.hpp"
#include "engine/serialization/FieldInfo.hpp" // N2_SERIALIZE_ENUM

namespace N2Engine
{
    class Positionable;
}

namespace N2Engine::Rendering
{
    /// Which way a Crowd's sprites face
    enum class CrowdFacing
    {
        Camera,  ///< square to the camera
        Upright, ///< standing up along the world's +Y, turned about it towards the camera: people, trees
        Ground,  ///< flat on the world's XZ plane, seen from above
    };
    N2_SERIALIZE_ENUM(CrowdFacing, {
                      { CrowdFacing::Camera, "Camera" },
                      { CrowdFacing::Upright, "Upright" },
                      { CrowdFacing::Ground, "Ground" }
                      })

    enum class CrowdBlend
    {
        Cutout,   ///< a pixel is drawn or not (half of the alpha); sprites hide each other correctly at any distance
        Alpha,    ///< blended, in the order the sprites lie in memory, which is not back to front
        Additive, ///< added to what is behind, for which the order does not matter: sparks, glows
    };
    N2_SERIALIZE_ENUM(CrowdBlend, {
                      { CrowdBlend::Cutout, "Cutout" },
                      { CrowdBlend::Alpha, "Alpha" },
                      { CrowdBlend::Additive, "Additive" }
                      })

    /**
     * Many simple things made and drawn by one component (issue #563, docs/entities.html#crowd): Spawn makes entities in the
     * scene's store (ECS::Entities) from this component's settings, and each is drawn as a sprite, or as a copy of `mesh`
     * when it has one.
     *
     * Its entities are a group of their own (ECS::EntityGroup): they are counted, cleared and drawn without looking at any
     * other, and they end with the component. They have a Position and a Velocity, a Lifetime when `lifetime` is over 0, and
     * the component types that `components` names. After that they are the systems' affair: moving this object does not move
     * them.
     *
     * Where they start and how fast is random, from `seed` and how many were made before: the same calls give the same crowd
     * on every machine. None is made in a scene opened for editing.
     *
     * It starts, which makes startCount of them, when it attaches or at its first Spawn. In a lockstep or rollback session it
     * starts at the end of the tick it attached in, and Spawn and Clear work in ticks only (docs/entities.html#rollback).
     */
    class Crowd final : public IRenderable, public ECS::EntitySource
    {
    public:
        /// The most entities one Crowd has at once, whatever maxCount says
        static constexpr int kMaxCountLimit = 1'000'000;

        explicit Crowd(GameObject &gameObject);
        ~Crowd() override;

        [[nodiscard]] std::string GetTypeName() const override;

        // Component
        void OnAttach() override;
        void OnDestroy() override;

        // ECS::EntitySource
        [[nodiscard]] const Component &SourceComponent() const override { return *this; }
        [[nodiscard]] ECS::EntityGroup &SourceGroup() override { return _group; }
        void StartEntities() override;

        /**
         * Makes up to `count` entities, fewer when maxCount is reached, and says how many. They start in the box of half
         * extents `area` around `at`, or around this object when it is not given, with a velocity in `velocity` plus or minus
         * `velocitySpread`; box and velocity turn with the object. The handles are appended to `created` when it is not null.
         * 0 when the object is in no scene. Throws std::logic_error between the ticks of a session.
         */
        std::size_t Spawn(int count, const std::optional<Math::Vector3> &at = {}, std::vector<ECS::Entity> *created = nullptr);
        /// Destroys its entities
        void Clear();
        [[nodiscard]] std::size_t GetCount() const { return _group.Count(); }

        /**
         * What entities spawned from now on start with: adds the component type, or sets the value of one that is there,
         * the crowd's own Position, Velocity and Lifetime aside (those come from the settings; std::invalid_argument).
         * `value`: the whole component, as bytes. Not saved: `components` is.
         */
        void SetComponent(ECS::ComponentId type, std::span<const std::byte> value);
        /// What SetComponent gave for the type, or its defaults
        [[nodiscard]] std::vector<std::byte> GetComponent(ECS::ComponentId type) const;

        // IRenderable
        [[nodiscard]] RenderQueueKey GetRenderQueue() const override;
        [[nodiscard]] bool DrawsInQueue(RenderQueue queue) const override;
        void Render(Renderer::Common::IRenderer *renderer) override;
        void RenderInQueue(Renderer::Common::IRenderer *renderer, const Renderer::Common::RenderState &state,
                           RenderQueue queue) override;
        void InitializeRenderResources(Renderer::Common::IRenderer *renderer) override;
        void CleanupRenderResources(Renderer::Common::IRenderer *renderer) override;
        /// Around the sprites or meshes as they were last drawn
        [[nodiscard]] std::optional<BoundingBox> GetWorldBounds() const override { return _bounds; }

        /// One quad an entity (4 vertices, 6 indices, in the store's order) facing `camera` as `facing` says, on the shared
        /// worker pool. In world space.
        void BuildQuads(Renderer::Common::MeshData &mesh, const CameraBasis &camera);

        /// One instance an entity, for its mesh, on the shared worker pool: where its Position, Rotation and Scale put it, in
        /// its Tint. The ones whose scale mirrors come last; returns how many come before them.
        std::size_t BuildInstances(std::vector<Renderer::Common::MeshInstance> &instances);

        /// How many are made when the component attaches
        void SetStartCount(int count) { _startCount = count; }
        [[nodiscard]] int GetStartCount() const { return _startCount; }
        void SetMaxCount(int count) { _maxCount = count; }
        [[nodiscard]] int GetMaxCount() const { return _maxCount; }
        void SetArea(const Math::Vector3 &halfExtents) { _area = halfExtents; }
        [[nodiscard]] const Math::Vector3 &GetArea() const { return _area; }
        void SetVelocity(const Math::Vector3 &velocity) { _velocity = velocity; }
        [[nodiscard]] const Math::Vector3 &GetVelocity() const { return _velocity; }
        void SetVelocitySpread(const Math::Vector3 &spread) { _velocitySpread = spread; }
        [[nodiscard]] const Math::Vector3 &GetVelocitySpread() const { return _velocitySpread; }
        /// Seconds an entity lives; 0 for ever
        void SetLifetime(float seconds) { _lifetime = seconds; }
        [[nodiscard]] float GetLifetime() const { return _lifetime; }
        /// Entity component types by name, with commas between them
        void SetComponents(const std::string &names) { _components = names; }
        [[nodiscard]] const std::string &GetComponents() const { return _components; }
        void SetSeed(int seed) { _seed = seed; }
        [[nodiscard]] int GetSeed() const { return _seed; }

        /// What each is drawn as instead of a sprite; null for sprites. The settings of the sprite's picture (texture, size,
        /// facing, blendMode) then do nothing: the mesh has materials.
        void SetMesh(std::shared_ptr<Mesh> mesh) { _mesh = std::move(mesh); }
        [[nodiscard]] const std::shared_ptr<Mesh> &GetMesh() const { return _mesh; }
        /// The material of submesh `index`; null for lit white
        void SetMaterial(std::size_t index, std::shared_ptr<Material> material);
        [[nodiscard]] std::shared_ptr<Material> GetMaterial(std::size_t index) const;
        /// With a mesh: an entity without a Rotation is turned about the up axis so that the mesh's +Z goes along its Velocity
        void SetFaceVelocity(bool face) { _faceVelocity = face; }
        [[nodiscard]] bool GetFaceVelocity() const { return _faceVelocity; }

        void SetTexture(std::shared_ptr<Texture> texture) { _texture = std::move(texture); }
        [[nodiscard]] const std::shared_ptr<Texture> &GetTexture() const { return _texture; }
        void SetColor(const Common::Color &color) { _color = color; }
        [[nodiscard]] const Common::Color &GetColor() const { return _color; }
        /// Width and height, in world units
        void SetSize(const Math::Vector2 &size) { _size = size; }
        [[nodiscard]] const Math::Vector2 &GetSize() const { return _size; }
        void SetFacing(CrowdFacing facing) { _facing = facing; }
        [[nodiscard]] CrowdFacing GetFacing() const { return _facing; }
        void SetBlendMode(CrowdBlend blend) { _blendMode = blend; }
        [[nodiscard]] CrowdBlend GetBlendMode() const { return _blendMode; }
        /// Among transparent renderables (Alpha and Additive): lower draws first
        void SetSortingOrder(int order) { _sortingOrder = order; }
        [[nodiscard]] int GetSortingOrder() const { return _sortingOrder; }

        static constexpr bool IsSingleton = false;

    private:
        int _startCount = 100;
        int _maxCount = 10'000;
        Math::Vector3 _area{5.0f, 0.0f, 5.0f};
        Math::Vector3 _velocity = Math::Vector3::Zero;
        Math::Vector3 _velocitySpread = Math::Vector3::Zero;
        float _lifetime = 0.0f;
        std::string _components;
        int _seed = 1;
        std::shared_ptr<Mesh> _mesh;
        std::vector<std::shared_ptr<Material>> _materials;
        bool _faceVelocity = false;
        std::shared_ptr<Texture> _texture;
        Common::Color _color = Common::Color::White;
        Math::Vector2 _size{1.0f, 1.0f};
        CrowdFacing _facing = CrowdFacing::Camera;
        CrowdBlend _blendMode = CrowdBlend::Cutout;
        int _sortingOrder = 0;

        ECS::EntityGroup _group; // its counter is how many were made since the start, for the random numbers
        ECS::EntitySourceLink _link;
        std::map<ECS::ComponentId, std::vector<std::byte>> _values; // SetComponent's
        std::string _warnedComponents; // the `components` whose unknown names were logged

        MeshDrawing::DrawResources _meshResources;
        std::vector<Renderer::Common::MeshInstance> _instances;
        Renderer::Common::MeshData _meshData;
        std::optional<BoundingBox> _bounds;
        Renderer::Common::IRenderer *_renderer = nullptr;
        std::weak_ptr<const void> _rendererLifetime;
        Renderer::Common::IMesh *_quads = nullptr;
        Renderer::Common::IMaterial *_material = nullptr;
        GpuCache::Handle _textureHandle;
        bool _warnedDraw = false;

        [[nodiscard]] ECS::EntityTemplate MakeTemplate();
        std::size_t Make(ECS::Entities &store, const Positionable &place, int count, const std::optional<Math::Vector3> &at,
                         std::vector<ECS::Entity> *created);
        void DrawMeshes(Renderer::Common::IRenderer *renderer, const Renderer::Common::RenderState &state, RenderQueue queue);
        void BindRenderer(Renderer::Common::IRenderer *renderer);
        void ReleaseRenderResources(bool callRenderer);
        void WarnDraw(std::string_view why);
    };
}

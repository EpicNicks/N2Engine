#pragma once

#include <cstdint>
#include <string>
#include <memory>
#include <set>
#include <string_view>
#include <vector>
#include <initializer_list>
#include <functional>
#include <queue>
#include <nlohmann/json.hpp>

#include <renderer/common/Renderer.hpp>
#include "engine/ComponentConcepts.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/base/Asset.hpp"
#include "engine/base/LifetimeToken.hpp"

namespace N2Engine
{
    class PrefabFile;

    namespace Scheduling
    {
        class CoroutineScheduler;
    }

    namespace Tweening
    {
        class Tweens;
    }

    namespace Physics2D
    {
        class Physics2DWorld;
    }

    namespace ECS
    {
        class Entities;
        class EntityGroup;
        class EntityPrefab;
        struct EntitiesSnapshot;
        enum class SystemStage : std::uint8_t;
    }

    namespace AI
    {
        class Walkers;
    }

    namespace Rendering
    {
        class EntityLooks;
        class EntitySprites;
        class MeshPass;
        class SpriteBatcher;
    }

    class Camera;
    class Component;
    class GameObject;
    class IRenderable;

    class Scene : public Base::Asset
    {
        friend class SceneManager;
        friend class Application;
        friend class GameObject;

    private:
        std::vector<std::shared_ptr<GameObject>> _rootGameObjects;
        // Raw views of components owned by GameObjects. Every path that removes a component or
        // object from this scene goes through DetachComponent, so these never hold freed pointers.
        // DetachComponent nulls an entry (the component knows its index: Component::_sceneSlot), and CompactComponents
        // closes the gaps later, keeping the order: the update order is the order the components attached in.
        // mutable: OnAllActiveComponents (const) compacts once it is done
        mutable std::vector<Component*> _components;
        // The per-frame callbacks of the component at the same index, 0 for a nulled entry: a pass reads these bytes and
        // touches only the components it calls
        mutable std::vector<FrameCallbacks> _componentCallbacks;
        mutable bool _componentsHaveGaps = false;
        mutable int _componentIterationDepth = 0;
        // Read from _attachHead on; entries taken or removed are null (Component::_attachSlot is the index)
        std::vector<Component*> _attachQueue;
        std::size_t _attachHead = 0;
        bool _attachQueueProcessed = false; // see HasProcessedAttachQueue
        bool _hasAttached = false;      // something was taken from the queue since the scene began
        bool _hasEntityObjects = false; // an EntityObject joined the queue since the last ConvertEntityObjects
        std::set<std::string> _lostByEntities; // what ConvertEntityObjects warned about
        std::vector<Component*> _attaching; // components in OnAttach, innermost last; DetachComponent nulls them
        std::vector<Rendering::Light*> _sceneLights;

        std::unique_ptr<Scheduling::CoroutineScheduler> _coroutineScheduler;

        std::unique_ptr<Tweening::Tweens> _tweens;

        // Created by the first 2D component that attaches, so a scene without any has none. Components hold weak references:
        // an object can outlive its scene's world.
        std::shared_ptr<Physics2D::Physics2DWorld> _physics2DWorld;

        // Where its NavAgents are, for each other and for the entities that steer
        std::unique_ptr<AI::Walkers> _walkers;

        // Made when something first asks for it, so a scene without entities has none
        std::unique_ptr<ECS::Entities> _entities;

        // What the scene's own objects with an EntityObject became: the group they are in, and as they were at first, in a group
        // of number kAuthoredGroup
        static constexpr std::uint32_t kAuthoredGroup = 1;
        std::unique_ptr<ECS::EntityGroup> _authoredGroup;
        std::unique_ptr<ECS::EntitiesSnapshot> _authoredEntities;

        struct KeptPrefab
        {
            Math::UUID uuid;
            std::shared_ptr<const ECS::EntityPrefab> prefab;
            std::shared_ptr<const PrefabFile> file;
            std::uint64_t types = 0; // ComponentTypes::Redefinitions when it was made
        };
        std::vector<KeptPrefab> _entityPrefabs; // few: looked through

        // Draws runs of alike Sprite2D components of the Transparent queue as one draw call (issue #445); made by the first Render,
        // and keeps its GPU meshes between frames
        std::unique_ptr<Rendering::SpriteBatcher> _spriteBatcher;
        // Leaves out the MeshRenderers out of view and draws alike opaque ones as instances (issue #563); made likewise
        std::unique_ptr<Rendering::MeshPass> _meshPass;
        /// Draws the entities that have a Look (made with the first store that is drawn; it holds their assets)
        std::unique_ptr<Rendering::EntityLooks> _entityLooks;
        std::unique_ptr<Rendering::EntitySprites> _entitySprites;

        std::queue<std::shared_ptr<GameObject>> _markedForDestructionQueue;
        // diagnostics
        mutable bool _hasWarnedNoLights = false;

        // Expires when this scene is freed (e.g. on a scene switch); script handles to the scene check it
        Base::LifetimeToken _lifetime;

        // Opened for editing (SetEditMode)
        bool _editMode = false;

        // Set by SceneManager's own destructor (static destruction at process exit): the scenes it still
        // holds are then freed without the drop teardown, as the systems OnDestroy uses may already be gone
        bool _skipDropTeardown = false;

    private:
        explicit Scene(std::string name);

    public:
        std::string sceneName;

    public:
        /// This scene's 2D physics world, null until a 2D component attaches
        [[nodiscard]] Physics2D::Physics2DWorld *GetPhysics2DWorld() const { return _physics2DWorld.get(); }
        /// Creates it if needed; null in a build without Box2D
        [[nodiscard]] std::shared_ptr<Physics2D::Physics2DWorld> GetOrCreatePhysics2DWorld();

        /// Those a NavAgent goes round, as of the beginning of this fixed tick
        [[nodiscard]] const AI::Walkers &GetWalkers() const { return *_walkers; }

        /// This scene's entity store (docs/entities.html), null until something makes it
        [[nodiscard]] ECS::Entities *GetEntities() const { return _entities.get(); }
        /// Makes it if needed, with the engine's own systems in it. It goes, with its systems, when the scene is cleared.
        [[nodiscard]] ECS::Entities &GetOrCreateEntities();
        /// Runs the store's systems of a stage on the process's worker pool; nothing without a store. Application calls it
        /// after FixedUpdate and after LateUpdate.
        void RunEntitySystems(ECS::SystemStage stage, float deltaTime) const;
        /// The attached components (and places of ones removed since the last pass)
        [[nodiscard]] std::size_t GetComponentCount() const { return _components.size(); }

        /// Makes entities of the objects with an EntityObject that are about to attach (docs/entities.html#objects). Part of
        /// ProcessAttachQueue; a network session does it first, so that it knows the scene's own.
        void ConvertEntityObjects();
        /// A prefab as entities, for EntityPrefab::Spawn. Kept until its file is loaded again or the scene is cleared, so only the
        /// first call builds its objects. Throws std::runtime_error, beginning with `caller`, when there is none to be had.
        [[nodiscard]] std::shared_ptr<const ECS::EntityPrefab> GetEntityPrefab(const std::string &pathOrUuid,
                                                                               std::string_view caller = "GetEntityPrefab");
        /// How many of the store's entities the scene's own objects became. Not those a session made again.
        [[nodiscard]] std::size_t CountAuthoredEntities() const;
        /// For a session, at the start of each of its ticks: makes the entities that the scene's own objects became, in a
        /// store that has not had them, which is empty then. A rollback to before the first tick takes them away again.
        void MakeAuthoredEntities();

        ~Scene() override;
        // Not movable: GameObjects and the coroutine scheduler hold pointers to their Scene, which a
        // move would leave pointing at the moved-from object (scenes live behind unique_ptr instead)
        Scene(Scene &&) = delete;
        Scene& operator=(Scene &&) = delete;

        Scene(const Scene &) = delete;
        Scene& operator=(const Scene &) = delete;

        static std::unique_ptr<Scene> Create(const std::string &name);

        void AddRootGameObject(std::shared_ptr<GameObject> gameObject);
        void AddRootGameObjects(const std::vector<std::shared_ptr<GameObject>> &gameObjects);
        void AddRootGameObjects(std::initializer_list<std::shared_ptr<GameObject>> gameObjects);

        bool RemoveRootGameObject(std::shared_ptr<GameObject> gameObject);

        bool DestroyGameObject(std::shared_ptr<GameObject> gameObject);

        [[nodiscard]] const std::vector<std::shared_ptr<GameObject>>& GetRootGameObjects() const
        {
            return _rootGameObjects;
        }

        [[nodiscard]] size_t GetRootGameObjectCount() const { return _rootGameObjects.size(); }

        void TraverseAll(std::function<void(std::shared_ptr<GameObject>)> callback) const;
        void TraverseAllActive(std::function<void(std::shared_ptr<GameObject>)> callback) const;
        bool TraverseUntil(std::function<bool(std::shared_ptr<GameObject>)> callback) const;

        [[nodiscard]] std::shared_ptr<GameObject> FindGameObject(const std::string &name) const;
        /// The first GameObject (in traversal order) whose tag is exactly this, or nullptr
        [[nodiscard]] std::shared_ptr<GameObject> FindGameObjectWithTag(const std::string &tag) const;
        /// Every GameObject in the scene (active or not) whose tag is exactly this, in traversal order
        [[nodiscard]] std::vector<std::shared_ptr<GameObject>> FindGameObjectsWithTag(const std::string &tag) const;
        /// The same as FindGameObjectsWithTag (the older name)
        [[nodiscard]] std::vector<std::shared_ptr<GameObject>> FindGameObjectsByTag(const std::string &tag) const;
        std::shared_ptr<GameObject> FindGameObjectByUUID(Math::UUID uuid);

        [[nodiscard]] std::vector<std::shared_ptr<GameObject>> GetAllGameObjects() const;

        template <DerivedFromComponent T>
        T* FindObjectByType(bool includeInactive = true) const;
        template <DerivedFromComponent T>
        std::vector<T*> FindObjectsByType(bool includeInactive = true) const;

        /// Where CollectLighting finds the scene's lights
        enum class LightingSource
        {
            /// The lights that attached to the scene (OnAttach ran): the game's. A scene that was only loaded
            /// has none, so it is lit by the default light.
            Attached,
            /// Every active light in the hierarchy (a Light component on an object active in the hierarchy),
            /// attached or not, in traversal order, as Render finds renderables. Edit mode (the editor's
            /// viewport) uses it: components of a scene opened for editing never attach.
            Hierarchy,
        };

        /// The lighting Application::Render gives the renderer: the first lights of each type that fit
        /// (SceneLightingData::MAX_*), or one default directional light when the scene has no active light.
        /// In edit mode (IsEditMode) the lights come from the hierarchy, otherwise from the attached ones.
        [[nodiscard]] Renderer::Common::SceneLightingData CollectLighting() const;
        /// CollectLighting with the lights taken from `source`, whatever the mode
        [[nodiscard]] Renderer::Common::SceneLightingData CollectLighting(LightingSource source) const;

        /**
         * Marks the scene as opened for editing, not to run (the editor host does, for every scene it loads). Its
         * components never attach (nothing calls ProcessAttachQueue), so in edit mode:
         * - CollectLighting finds the lights in the hierarchy (LightingSource::Hierarchy), so the scene's lights
         *   light the editor's viewport;
         * - changing a GameObject's active state (SetActive, or reparenting it under an inactive object) runs no
         *   OnEnable/OnDisable on its components: they were never enabled, and a script's OnEnable must not run
         *   because someone toggled a checkbox.
         * Off by default; a scene in the game's loop never has it.
         */
        void SetEditMode(const bool editMode) { _editMode = editMode; }
        [[nodiscard]] bool IsEditMode() const { return _editMode; }

        /**
         * Draws the scene's renderables through `renderer` (Application::Render calls it each frame, after
         * setting the camera's view/projection and the lighting on the renderer).
         *
         * One traversal collects the active renderables (active components on objects active in the
         * hierarchy, depth first, parents before children, in component order). Then:
         * 1. Opaque renderables draw in that traversal order, with RenderState::Opaque() (not blended).
         * 2. Transparent renderables draw after all of them, stable-sorted by sortKey (ascending), then by
         *    camera-space depth of their world position, back to front, with RenderState::Transparent().
         *    A renderable whose object has no Positionable sorts at depth 0 (at the camera).
         * Each renderable's queue (GetRenderQueue, then DrawsInQueue for each queue) is read once, before
         * anything draws. A renderable that draws in both queues is called once in each (RenderInQueue with
         * that queue): in hierarchy order among the opaque ones, and sorted among the transparent ones.
         *
         * `hidden`, when given, is an object of this scene whose whole subtree is left out (the editor's prefab stage
         * hides the instance it shows the prefab in place of): render only, nothing about the objects changes.
         */
        void Render(Renderer::Common::IRenderer *renderer, const Camera &camera, const GameObject *hidden = nullptr);
        /// Bends the skinned meshes to where their bones are now, as Render does first. For who moves bones after it and then asks
        /// where the meshes are (the editor's preview).
        void PoseSkinnedMeshes() const;
        [[nodiscard]] Scheduling::CoroutineScheduler* GetCoroutineScheduler() const;
        /// This scene's tweens (docs/tweens.html)
        [[nodiscard]] Tweening::Tweens &GetTweens() const { return *_tweens; }
        /// Expires when this scene is freed (for references that must not dangle, e.g. from Lua)
        [[nodiscard]] std::weak_ptr<const bool> GetLifetimeToken() const { return _lifetime.Get(); }

        void ProcessAttachQueue();
        /// Whether ProcessAttachQueue has run to its end: the components the scene was loaded with have had their OnAttach
        [[nodiscard]] bool HasProcessedAttachQueue() const { return _attachQueueProcessed; }
        /// Moves the scene's tweens on by the frame's scaled time. Application calls it first in a frame, so a tween's time
        /// counts from the frame after the one it was started in.
        void AdvanceTweens() const;
        void Update() const;
        void FixedUpdate() const;
        void LateUpdate() const;
        void AdvanceCoroutines() const;
        void ProcessDestroyed();
        void OnApplicationQuit() const;
        void OnApplicationFocus(bool focused) const;
        void OnSafeAreaChanged(int left, int top, int right, int bottom) const;
        void Clear();

        [[nodiscard]] nlohmann::json Serialize() const override;
        void Deserialize(const nlohmann::json &j) override;

        static std::unique_ptr<Scene> FromJSON(const nlohmann::json &j, bool validate = false);

        /// The same type name as SceneFile's: a scene is one kind of asset, in two forms
        static constexpr std::string_view ResourceTypeName = "Scene";
        std::string GetResourceType() const override;

    private:
        static void CollectRenderablesRecursive(const std::shared_ptr<GameObject> &gameObject,
                                                std::vector<IRenderable *> &out, const GameObject *hidden = nullptr);
        static void CollectLightsRecursive(const std::shared_ptr<GameObject> &gameObject,
                                           std::vector<Rendering::Light *> &out);
        static void TraverseGameObjectRecursive(std::shared_ptr<GameObject> gameObject,
                                                const std::function<void(std::shared_ptr<GameObject>)> &callback,
                                                bool onlyActive = false);
        static bool TraverseGameObjectUntil(std::shared_ptr<GameObject> gameObject,
                                            const std::function<bool(std::shared_ptr<GameObject>)> &callback);
        void AddComponentToAttachQueue(Component *component);
        /// Forgets a component: drops it from _components, _sceneLights and the attach queue.
        /// Called before a component is freed or leaves this scene (RemoveComponent, SetScene, Clear).
        void DetachComponent(Component *component);

        /// Calls `method` on every active component that has one of `callbacks`, in attach order
        template <typename... Arguments>
        void OnAllActiveComponents(FrameCallbacks callbacks, void (Component::*method)(Arguments...), Arguments... arguments) const;
        /// Whether the component attached to this scene (got OnAttach here) and is still registered
        [[nodiscard]] bool IsAttachedHere(const Component *component) const;
        /// Closes the gaps DetachComponent left in _components. Does nothing while a pass over them runs.
        void CompactComponents() const;

        /// Clear(); attachedOnly: only components that attached to this scene (are in _components) get
        /// OnDisable/OnDestroy, the rest are released without callbacks (a scene dropped unloaded)
        void ClearImpl(bool attachedOnly);
        /// Whether any component has attached to this scene (got OnAttach here) and is still registered
        [[nodiscard]] bool HasAttachedComponents() const;

        /// Warns, once for each `what`, that an object became an entity without it
        void NoteLostByEntity(const std::string &what, const GameObject &object);
        /// Clears the references that the rest of the scene has to objects that are about to be freed
        void ForgetObjects(const std::vector<std::shared_ptr<GameObject>> &objects) const;
        /// Takes objects that are marked, and had their OnDestroy, out of the scene and frees their components
        void PurgeMarked(const std::vector<std::shared_ptr<GameObject>> &marked);

        void MarkHierarchyForDestruction(std::shared_ptr<GameObject> gameObject,
                                         std::vector<std::shared_ptr<GameObject>> &markedObjects);
        void CallOnDestroyForGameObject(std::shared_ptr<GameObject> gameObject, bool attachedOnly = false);
        static void PurgeMarkedGameObject(const std::shared_ptr<GameObject> &gameObject);
    };
}

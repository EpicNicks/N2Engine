#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <typeinfo>
#include <functional>
#include <memory>
#include <utility>
#include <format>

#include <math/UUID.hpp>
#include <profiler/Profiler.hpp>

#include "engine/prefabs/PrefabFile.hpp"
#include "engine/prefabs/PrefabNesting.hpp"
#include "engine/physics2d/Physics2DWorld.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/scheduling/CoroutineScheduler.hpp"
#include "engine/Camera.hpp"
#include "engine/IRenderable.hpp"
#include "engine/serialization/JsonLimits.hpp"
#include "engine/serialization/ReferenceResolver.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/rendering/EntityLooks.hpp"
#include "engine/rendering/EntitySprites.hpp"
#include "engine/rendering/MeshPass.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/RenderCamera.hpp"
#include "engine/rendering/RenderSettings.hpp"
#include "engine/rendering/SpriteBatcher.hpp"
#include "engine/Logger.hpp"
#include "engine/Time.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/animation/SkinnedMesh.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntitiesSnapshot.hpp"
#include "engine/ecs/EntityObject.hpp"
#include "engine/ecs/EntityPrefab.hpp"
#include "engine/navigation/Walkers.hpp"
#include "engine/plugins/PluginEntities.hpp"
#include "engine/Time.hpp"
#include "engine/tween/Tweens.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaSystems.hpp"
#endif
#include "engine/jobs/WorkerPool.hpp"
#include "engine/Positionable.hpp"

using namespace N2Engine;

Scene::Scene(std::string name)
    : _coroutineScheduler(std::make_unique<Scheduling::CoroutineScheduler>(this)),
      _tweens(std::make_unique<Tweening::Tweens>(*this)), _walkers(std::make_unique<AI::Walkers>()),
      sceneName(std::move(name)) {}

Scene::~Scene()
{
    // A scene dropped without being loaded (a superseded pending instance, a GetScene copy, the scene
    // AddScene(scene, false) snapshots) is normally never attached, so this is a no-op. If its owner did
    // run ProcessAttachQueue on it, the components that attached get the normal Clear teardown, so what
    // their OnAttach acquired (physics bodies, audio sources, script subscriptions) is released. Components
    // that never attached get no OnDisable/OnDestroy, as there is no setup to undo.
    if (!_skipDropTeardown && HasAttachedComponents())
    {
        // A destructor must not throw: a throwing callback ends the teardown here (as it would end Clear)
        try
        {
            ClearImpl(true);
        }
        catch (const std::exception &e)
        {
            // Logging must not throw out of the destructor either (that would terminate)
            try
            {
                Logger::Error(std::format("Scene '{}': teardown of a dropped scene threw: {}", sceneName, e.what()));
            }
            catch (...) {}
        }
        catch (...)
        {
            try
            {
                Logger::Error(std::format("Scene '{}': teardown of a dropped scene threw", sceneName));
            }
            catch (...) {}
        }
    }

    // Objects can outlive their scene (held by a script, or removed from the hierarchy without leaving
    // it). Cut every one loose, so none keeps a pointer to this scene for its destructor to use.
    // No callbacks run: this only updates the bookkeeping.
    std::vector<GameObject *> members;
    for (const auto &root : _rootGameObjects)
    {
        members.push_back(root.get());
    }
    for (const auto *list : {&_components, &_attachQueue})
    {
        for (const Component *component : *list)
        {
            if (component)
            {
                members.push_back(&component->GetGameObject());
            }
        }
    }
    for (GameObject *member : members)
    {
        if (member->GetScene() == this)
        {
            member->SetScene(nullptr);
        }
    }
}


std::unique_ptr<Scene> Scene::Create(const std::string &name)
{
    return std::unique_ptr<Scene>(new Scene{name});
}

void Scene::PoseSkinnedMeshes() const
{
    std::vector<IRenderable *> renderables;
    for (const auto &rootObject : _rootGameObjects)
    {
        CollectRenderablesRecursive(rootObject, renderables);
    }
    Animation::SkinnedMesh::Pose(renderables);
}

void Scene::Render(Renderer::Common::IRenderer *renderer, const Camera &camera, const GameObject *hidden)
{
    if (!renderer)
    {
        return;
    }

    // Renderables that face the camera (particle billboards) read it from here: their draws get none
    const Rendering::RenderCamera::Scope cameraScope(camera);

    Profiling::ScopeSequence stages;
    N2_PROFILE_NEXT(stages, Render, "Collect renderables");
    // One traversal, in the order rendering has always used
    std::vector<IRenderable *> renderables;
    for (const auto &rootObject : _rootGameObjects)
    {
        CollectRenderablesRecursive(rootObject, renderables, hidden);
    }
    N2_PROFILE_NEXT(stages, Animation, "Skinned meshes");
    Animation::SkinnedMesh::Pose(renderables);
    N2_PROFILE_NEXT(stages, Render, "Cull and queue");

    struct TransparentEntry
    {
        IRenderable *renderable; // null for entities
        int sortKey;
        float depth; // distance in front of the camera, along its view direction
        Rendering::EntityLooks::Blended entities{};
    };

    // MeshRenderers out of view are left out here, and the opaque ones that look alike share a draw below (issue #563)
    if (!_meshPass)
    {
        _meshPass = std::make_unique<Rendering::MeshPass>();
    }
    _meshPass->Begin(*renderer, camera);

    // Split by queue before anything draws. Opaque keeps the traversal order exactly. A renderable that
    // draws in both queues (DrawsInQueue) goes in both lists.
    std::vector<IRenderable *> opaque;
    std::vector<TransparentEntry> transparent;
    opaque.reserve(renderables.size());
    const Matrix4 &view = camera.GetViewMatrix();
    for (IRenderable *renderable : renderables)
    {
        const Rendering::MeshRenderer *mesh = renderable->AsMeshRenderer();
        if (mesh && !_meshPass->Admit(*mesh))
        {
            continue;
        }
        // A MeshRenderer's sort key is always 0, and which queues it draws in is asked just below
        const RenderQueueKey key = mesh ? RenderQueueKey{} : renderable->GetRenderQueue();
        if (renderable->DrawsInQueue(RenderQueue::Opaque))
        {
            opaque.push_back(renderable);
        }
        if (!renderable->DrawsInQueue(RenderQueue::Transparent))
        {
            continue;
        }

        float depth = 0.0f;
        if (const Positionable *positionable = renderable->GetGameObject().GetPositionable())
        {
            // The camera looks down its -Z axis, so view-space z is minus the depth
            const Math::Vector3 p = positionable->GetPosition();
            depth = -(view(2, 0) * p.x + view(2, 1) * p.y + view(2, 2) * p.z + view(2, 3));
            if (!std::isfinite(depth))
            {
                depth = 0.0f; // keeps the sort's ordering strict
            }
        }
        transparent.push_back(TransparentEntry{renderable, key.sortKey, depth, {}});
    }

    // The entities with a Look (issue #563, docs/entities.html#look): those blended among the others, by their depth
    const bool drawsEntities = _entities != nullptr;
    N2_PROFILE_NEXT(stages, Render, "Entity looks");
    if (drawsEntities)
    {
        if (!_entityLooks)
        {
            _entityLooks = std::make_unique<Rendering::EntityLooks>();
            _entitySprites = std::make_unique<Rendering::EntitySprites>();
        }
        _entitySprites->Begin(*renderer, camera, *_entities);
        _entityLooks->Begin(*renderer, camera, *_entities);
        for (const Rendering::EntityLooks::Blended &look : _entityLooks->GetBlended())
        {
            transparent.push_back(TransparentEntry{nullptr, 0, look.depth, look});
        }
    }
    else
    {
        Rendering::EntityLooks::BeginWithout(*renderer);
        Rendering::EntitySprites::BeginWithout(*renderer);
    }

    N2_PROFILE_NEXT(stages, Render, "Sort transparent");
    // Lower sort keys first; within a key, back to front
    std::ranges::stable_sort(transparent, [](const TransparentEntry &a, const TransparentEntry &b) {
        if (a.sortKey != b.sortKey)
        {
            return a.sortKey < b.sortKey;
        }
        return a.depth > b.depth;
    });

    N2_PROFILE_NEXT(stages, Render, "Opaque pass");
    renderer->BeginGpuPass(Renderer::Common::GpuPass::Opaque);
    for (IRenderable *renderable : opaque)
    {
        if (Rendering::MeshRenderer *mesh = renderable->AsMeshRenderer())
        {
            _meshPass->Submit(*mesh);
            continue;
        }
        _meshPass->BeforeOther();
        renderable->RenderInQueue(renderer, Renderer::Common::RenderState::Opaque(), RenderQueue::Opaque);
    }
    _meshPass->Finish();
    if (drawsEntities)
    {
        _entityLooks->DrawOpaque();
    }
    N2_PROFILE_NEXT(stages, Render, "Transparent pass");
    renderer->BeginGpuPass(Renderer::Common::GpuPass::Transparent);
    // Consecutive sprites that look alike are drawn as one batch (issue #445); everything else draws itself, in the same order
    if (!_spriteBatcher)
    {
        _spriteBatcher = std::make_unique<Rendering::SpriteBatcher>();
    }
    _spriteBatcher->BeginPass(*renderer, Renderer::Common::RenderState::Transparent());
    for (const TransparentEntry &entry : transparent)
    {
        if (drawsEntities)
        {
            _entitySprites->DrawBefore(*_spriteBatcher, entry.sortKey, entry.depth);
        }
        if (entry.renderable == nullptr)
        {
            _spriteBatcher->Flush();
            _entityLooks->DrawBlended(entry.entities);
            continue;
        }
        if (_spriteBatcher->Submit(*entry.renderable))
        {
            continue;
        }
        entry.renderable->RenderInQueue(renderer, Renderer::Common::RenderState::Transparent(),
                                        RenderQueue::Transparent);
    }
    if (drawsEntities)
    {
        _entitySprites->DrawRest(*_spriteBatcher);
    }
    _spriteBatcher->EndPass();
}

void Scene::CollectRenderablesRecursive(const std::shared_ptr<GameObject> &gameObject, std::vector<IRenderable *> &out,
                                        const GameObject *hidden)
{
    if (gameObject == nullptr || !gameObject->IsActiveInHierarchy() || gameObject.get() == hidden)
    {
        return;
    }

    for (const auto &component : gameObject->GetAllComponents())
    {
        // The object is active in the hierarchy (above), so the component's own flag decides
        if (IRenderable *renderable = component->AsRenderable(); renderable && renderable->IsActiveSelf())
        {
            out.push_back(renderable);
        }
    }

    for (const auto &child : gameObject->GetChildren())
    {
        CollectRenderablesRecursive(child, out, hidden);
    }
}

void Scene::AddRootGameObject(std::shared_ptr<GameObject> gameObject)
{
    if (!gameObject || gameObject->GetParent())
    {
        return;
    }

    // Moving a root here from another scene: it used to stay in that scene's roots as well
    Scene *oldScene = gameObject->GetScene();
    if (oldScene && oldScene != this)
    {
        std::erase(oldScene->_rootGameObjects, gameObject);
    }

    // Only an object already in this scene can be one of its roots: a new one is not searched for
    if (oldScene != this || std::ranges::find(_rootGameObjects, gameObject) == _rootGameObjects.end())
    {
        _rootGameObjects.push_back(gameObject);
        gameObject->SetScene(this);
    }
}

void Scene::AddRootGameObjects(const std::vector<std::shared_ptr<GameObject>> &gameObjects)
{
    for (const auto &gameObject : gameObjects)
    {
        AddRootGameObject(gameObject);
    }
}

void Scene::AddRootGameObjects(std::initializer_list<std::shared_ptr<GameObject>> gameObjects)
{
    for (const auto &gameObject : gameObjects)
    {
        AddRootGameObject(gameObject);
    }
}

bool Scene::RemoveRootGameObject(std::shared_ptr<GameObject> gameObject)
{
    if (const auto it = std::ranges::find(_rootGameObjects, gameObject); it != _rootGameObjects.end())
    {
        (*it)->SetScene(nullptr);
        _rootGameObjects.erase(it);
        return true;
    }
    return false;
}

bool Scene::DestroyGameObject(std::shared_ptr<GameObject> gameObject)
{
    if (!gameObject)
    {
        return false;
    }
    // Another scene's object (or none's) would be purged from the wrong root list and scheduler
    if (gameObject->GetScene() != this)
    {
        Logger::Warn(std::format("DestroyGameObject: '{}' isn't in scene '{}'", gameObject->GetName(), sceneName));
        return false;
    }

    _markedForDestructionQueue.push(gameObject);
    return true;
}

void Scene::TraverseAll(std::function<void(std::shared_ptr<GameObject>)> callback) const
{
    for (const auto &root : _rootGameObjects)
    {
        TraverseGameObjectRecursive(root, callback, false);
    }
}

void Scene::TraverseAllActive(std::function<void(std::shared_ptr<GameObject>)> callback) const
{
    for (const auto &root : _rootGameObjects)
    {
        if (root->IsActiveInHierarchy())
        {
            TraverseGameObjectRecursive(root, callback, true);
        }
    }
}

void Scene::TraverseGameObjectRecursive(std::shared_ptr<GameObject> gameObject,
                                        const std::function<void(std::shared_ptr<GameObject>)> &callback,
                                        const bool onlyActive)
{
    if (!gameObject || (onlyActive && !gameObject->IsActiveInHierarchy()))
    {
        return;
    }

    // Process current object
    callback(gameObject);

    // Process children
    for (const auto &child : gameObject->GetChildren())
    {
        TraverseGameObjectRecursive(child, callback, onlyActive);
    }
}

std::shared_ptr<GameObject> Scene::FindGameObject(const std::string &name) const
{
    std::shared_ptr<GameObject> result = nullptr;

    TraverseUntil([&](const std::shared_ptr<GameObject> &gameObject)
    {
        if (gameObject->GetName() == name)
        {
            result = gameObject;
            return true;
        }
        return false;
    });

    return result;
}

std::shared_ptr<GameObject> Scene::FindGameObjectWithTag(const std::string &tag) const
{
    std::shared_ptr<GameObject> result = nullptr;

    TraverseUntil([&](const std::shared_ptr<GameObject> &gameObject)
    {
        if (gameObject->CompareTag(tag))
        {
            result = gameObject;
            return true;
        }
        return false;
    });

    return result;
}

std::vector<std::shared_ptr<GameObject>> Scene::FindGameObjectsWithTag(const std::string &tag) const
{
    std::vector<std::shared_ptr<GameObject>> results;

    TraverseAll([&](const std::shared_ptr<GameObject> &gameObject)
    {
        if (gameObject->CompareTag(tag))
        {
            results.push_back(gameObject);
        }
    });

    return results;
}

std::vector<std::shared_ptr<GameObject>> Scene::FindGameObjectsByTag(const std::string &tag) const
{
    return FindGameObjectsWithTag(tag);
}

std::shared_ptr<GameObject> Scene::FindGameObjectByUUID(const Math::UUID uuid)
{
    std::shared_ptr<GameObject> result = nullptr;

    TraverseUntil([&](const std::shared_ptr<GameObject> &gameObject)
    {
        if (gameObject->GetUUID() == uuid)
        {
            result = gameObject;
            return true;
        }
        return false;
    });

    return result;
}

std::vector<std::shared_ptr<GameObject>> Scene::GetAllGameObjects() const
{
    std::vector<std::shared_ptr<GameObject>> allObjects;

    TraverseAll([&](std::shared_ptr<GameObject> gameObject)
    {
        allObjects.push_back(gameObject);
    });

    return allObjects;
}

bool Scene::TraverseUntil(std::function<bool(std::shared_ptr<GameObject>)> callback) const
{
    for (const auto &root : _rootGameObjects)
    {
        if (TraverseGameObjectUntil(root, callback))
        {
            return true; // Early exit from entire traversal
        }
    }
    return false;
}

bool Scene::TraverseGameObjectUntil(std::shared_ptr<GameObject> gameObject,
                                    const std::function<bool(std::shared_ptr<GameObject>)> &callback)
{
    if (callback(gameObject))
    {
        return true;
    }

    for (const auto &child : gameObject->GetChildren())
    {
        if (TraverseGameObjectUntil(child, callback))
        {
            return true;
        }
    }

    return false;
}

bool Scene::IsAttachedHere(const Component *component) const
{
    return component->_sceneSlot < _components.size() && _components[component->_sceneSlot] == component;
}

void Scene::CompactComponents() const
{
    if (!_componentsHaveGaps || _componentIterationDepth > 0)
    {
        return;
    }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < _components.size(); ++i)
    {
        if (Component *component = _components[i])
        {
            _components[kept] = component;
            _componentCallbacks[kept] = _componentCallbacks[i];
            component->_sceneSlot = kept;
            ++kept;
        }
    }
    _components.resize(kept);
    _componentCallbacks.resize(kept);
    _componentsHaveGaps = false;
}

namespace
{
    /// The profiler's scopes of one pass over the components: one for each run of components of the same type, with how many
    /// it covers. One for each component would cost more than most of them take.
    class ComponentRuns
    {
    public:
        explicit ComponentRuns(const FrameCallbacks callbacks) : _callbacks(callbacks), _recording(Profiling::IsRecording()) {}
        ~ComponentRuns() { Finish(); }
        ComponentRuns(const ComponentRuns &) = delete;
        ComponentRuns &operator=(const ComponentRuns &) = delete;

        void Before(const Component &component)
        {
            if (!_recording)
            {
                return;
            }
            const std::type_info &type = typeid(component);
            if (_type != &type)
            {
                Finish();
                _type = &type;
                _open = Profiling::BeginScope(NameOf(component, type));
            }
            ++_calls;
        }

    private:
        void Finish()
        {
            if (_type != nullptr)
            {
                if (_calls > 1)
                {
                    Profiling::ScopeCalls(_open, _calls);
                }
                Profiling::EndScope(_open);
            }
            _type = nullptr;
            _calls = 0;
        }

        [[nodiscard]] Profiling::NameId NameOf(const Component &component, const std::type_info &type) const
        {
            // Types met before, by address: the pass changes type often in a scene of mixed objects
            struct Known
            {
                const std::type_info *type = nullptr;
                FrameCallbacks callbacks = 0;
                Profiling::NameId name = 0;
            };
            static std::array<Known, 256> known{};
            const auto hash = reinterpret_cast<std::uintptr_t>(&type);
            Known &entry = known[((hash >> 4) ^ (hash >> 12) ^ _callbacks) % known.size()];
            if (entry.type != &type || entry.callbacks != _callbacks)
            {
                entry = {&type, _callbacks,
                         Profiling::RegisterName(Profiling::Category::Component,
                                                 component.GetTypeName() + "." + std::string(PassName(_callbacks)))};
            }
            return entry.name;
        }

        static std::string_view PassName(const FrameCallbacks callbacks)
        {
            return callbacks == kUpdateCallback        ? "OnUpdate"
                   : callbacks == kFixedUpdateCallback ? "OnFixedUpdate"
                   : callbacks == kLateUpdateCallback  ? "OnLateUpdate"
                                                       : "other callbacks";
        }

        FrameCallbacks _callbacks;
        bool _recording;
        const std::type_info *_type = nullptr;
        std::uint32_t _calls = 0;
        Profiling::OpenScope _open;
    };
}

template <typename... Arguments>
void Scene::OnAllActiveComponents(const FrameCallbacks callbacks, void (Component::*const method)(Arguments...),
                                  Arguments... arguments) const
{
    // By index: callbacks can add components (appended, picked up this pass) or remove them
    // (nulled by DetachComponent while iterating), both of which would invalidate iterators
    // Scope guard: the depth must come back down (and nulls be compacted) even if a callback throws
    struct IterationScope
    {
        const Scene &scene;
        explicit IterationScope(const Scene &s) : scene(s) { ++scene._componentIterationDepth; }
        ~IterationScope()
        {
            --scene._componentIterationDepth;
            scene.CompactComponents();
        }
        IterationScope(const IterationScope &) = delete;
        IterationScope &operator=(const IterationScope &) = delete;
    } scope{*this};

    ComponentRuns runs(callbacks);
    for (std::size_t i = 0; i < _components.size(); ++i)
    {
        // A nulled entry has no callbacks
        if ((_componentCallbacks[i] & callbacks) == 0)
        {
            continue;
        }
        if (Component *c = _components[i]; c->IsActive())
        {
            runs.Before(*c);
            (c->*method)(arguments...);
        }
    }
}

void Scene::AddComponentToAttachQueue(Component *component)
{
    if (component->_attachSlot == Component::kNoSlot)
    {
        component->_attachSlot = _attachQueue.size();
        _attachQueue.push_back(component);
        _hasEntityObjects = _hasEntityObjects || component->AsEntityObject() != nullptr;
    }
}

void Scene::DetachComponent(Component *component)
{
    // Nulled, not erased: a running pass (a component's update removed a component) skips the entry, and removing many
    // components moves the rest once, in CompactComponents
    if (component->_sceneSlot != Component::kNoSlot)
    {
        _components[component->_sceneSlot] = nullptr;
        _componentCallbacks[component->_sceneSlot] = 0;
        component->_sceneSlot = Component::kNoSlot;
        _componentsHaveGaps = true;
    }
    if (component->_attachSlot != Component::kNoSlot)
    {
        _attachQueue[component->_attachSlot] = nullptr;
        component->_attachSlot = Component::kNoSlot;
    }
    // Tells ProcessAttachQueue that OnAttach removed it (or moved its object away)
    std::ranges::replace(_attaching, component, static_cast<Component *>(nullptr));
    std::erase_if(_sceneLights, [component](const Rendering::Light *light)
    {
        return static_cast<const Component *>(light) == component;
    });
}

void Scene::ProcessAttachQueue()
{
    N2_PROFILE_SCOPE(Frame, "Attach components");
    CompactComponents();
    // Take one entry at a time from the live queue: OnAttach can queue more components, or remove
    // pending ones (DetachComponent nulls them in _attachQueue), and neither may leave a stale pointer. An OnAttach that
    // processes the queue again empties it, which ends this loop too.
    while (true)
    {
        // Before each: an OnAttach may have made such objects, and none of their components may attach
        ConvertEntityObjects();
        if (_attachHead >= _attachQueue.size())
        {
            break;
        }
        _hasAttached = true;
        Component *c = std::exchange(_attachQueue[_attachHead], nullptr);
        ++_attachHead;
        if (c == nullptr)
        {
            continue;
        }
        c->_attachSlot = Component::kNoSlot;

        // OnAttach can remove (free) this component or move its object to another scene; either way
        // DetachComponent nulls its _attaching entry, and c must not be registered or touched again.
        // A stack, so an OnAttach that processes the queue again doesn't lose track of c.
        _attaching.push_back(c);
        struct AttachingScope
        {
            std::vector<Component *> &attaching;
            ~AttachingScope() { attaching.pop_back(); }
        } scope{_attaching};
        c->OnAttach();
        if (_attaching.back() != c)
        {
            continue;
        }

        // Registration is idempotent: a component re-queued after re-parenting isn't updated twice.
        // Lights get the per-frame callbacks like any component, and are also kept in the light list
        // that rendering reads.
        if (c->_sceneSlot == Component::kNoSlot)
        {
            c->_sceneSlot = _components.size();
            _components.push_back(c);
            _componentCallbacks.push_back(c->_frameCallbacks);
        }
        if (auto *light = dynamic_cast<Rendering::Light*>(c))
        {
            if (std::ranges::find(_sceneLights, light) == _sceneLights.end())
            {
                _sceneLights.push_back(light);
            }
        }
    }
    _attachQueue.clear();
    _attachHead = 0;
    _attachQueueProcessed = true;
}

void Scene::AdvanceTweens() const
{
    _tweens->Advance(Time::GetDeltaTime());
}

void Scene::Update() const
{
    OnAllActiveComponents(kUpdateCallback, &Component::OnUpdate);
}

void Scene::FixedUpdate() const
{
    {
        N2_PROFILE_SCOPE(Navigation, "Walkers");
        _walkers->Begin(*this);
    }
    {
        N2_PROFILE_SCOPE(Animation, "Animators");
        Animation::Animator::UpdateAll(*this, Time::GetFixedDeltaTime(), true);
    }
    OnAllActiveComponents(kFixedUpdateCallback, &Component::OnFixedUpdate);
}

void Scene::LateUpdate() const
{
    {
        N2_PROFILE_SCOPE(Animation, "Animators");
        Animation::Animator::UpdateAll(*this, Time::GetDeltaTime());
    }
    OnAllActiveComponents(kLateUpdateCallback, &Component::OnLateUpdate);
}

void Scene::AdvanceCoroutines() const
{
    _coroutineScheduler->Update();
}

void Scene::OnApplicationQuit() const
{
    OnAllActiveComponents(kQuitCallback, &Component::OnApplicationQuit);
}

void Scene::OnApplicationFocus(const bool focused) const
{
    OnAllActiveComponents(kQuitCallback, &Component::OnApplicationFocus, focused);
}

void Scene::OnSafeAreaChanged(const int left, const int top, const int right, const int bottom) const
{
    OnAllActiveComponents(kQuitCallback, &Component::OnSafeAreaChanged, left, top, right, bottom);
}

void Scene::Clear()
{
    ClearImpl(false);
}

bool Scene::HasAttachedComponents() const
{
    return std::ranges::any_of(_components, [](const Component *component) { return component != nullptr; });
}

void Scene::ClearImpl(const bool attachedOnly)
{
    if (_entities)
    {
        _entities->SetOpen(true); // a session's rule for its ticks (docs/entities.html#rollback), which are over
    }
    // Same teardown as ProcessDestroyed, so leaving a scene releases what its components hold
    // (physics bodies, audio sources, script state) instead of leaving it pointing at freed objects
    // attachedOnly: only objects with a component that attached here are torn down; the others are just
    // released from the scene, as they would be if nothing in the scene had attached
    std::vector<const GameObject *> attachedOwners;
    if (attachedOnly)
    {
        for (const Component *component : _components)
        {
            if (component)
            {
                attachedOwners.push_back(&component->GetGameObject());
            }
        }
    }
    const auto isTornDownHere = [&](const std::shared_ptr<GameObject> &obj)
    {
        return !attachedOnly || std::ranges::find(attachedOwners, obj.get()) != attachedOwners.end();
    };

    std::vector<std::shared_ptr<GameObject>> allObjects;
    for (const auto &root : _rootGameObjects)
    {
        MarkHierarchyForDestruction(root, allObjects);
    }
    for (const auto &obj : allObjects)
    {
        CallOnDestroyForGameObject(obj, attachedOnly);
    }
    // Only now, so each OnDestroy above could still use the other objects being torn down
    for (const auto &obj : allObjects)
    {
        if (isTornDownHere(obj))
        {
            obj->_isTornDown = true;
        }
        else
        {
            obj->_isMarkedForDestruction = false;
            obj->MarkActiveInHierarchyDirty();
        }
    }

    for (const auto &root : _rootGameObjects)
    {
        root->SetScene(nullptr); // detaches every component in the hierarchy
    }
    // And every torn-down object, under a root or not: one an OnDestroy above unlinked from its parent
    // would otherwise keep pointing at this scene after it's freed. (One it moved to another scene stays.)
    for (const auto &obj : allObjects)
    {
        if (obj->GetScene() == this)
        {
            obj->SetScene(nullptr);
        }
    }
    _rootGameObjects.clear();
    // What is left belongs to objects that are under no root: they are forgotten, so their slots mean nothing any more
    for (Component *component : _components)
    {
        if (component)
        {
            component->_sceneSlot = Component::kNoSlot;
        }
    }
    for (Component *component : _attachQueue)
    {
        if (component)
        {
            component->_attachSlot = Component::kNoSlot;
        }
    }
    _components.clear();
    _componentCallbacks.clear();
    _componentsHaveGaps = false;
    _attachQueue.clear();
    _attachHead = 0;
    _hasEntityObjects = false;
    _hasAttached = false;
    _attachQueueProcessed = false;
    _sceneLights.clear();
    _markedForDestructionQueue = {};
    _tweens->Clear();
    _physics2DWorld.reset(); // after every component let go of its body
    _authoredGroup.reset();
    _authoredEntities.reset();
    _entityPrefabs.clear();
    _entities.reset();       // after every OnDestroy, which may still use it
    _entityLooks.reset();    // they hold the assets they were drawn with
    _entitySprites.reset();
}

std::shared_ptr<Physics2D::Physics2DWorld> Scene::GetOrCreatePhysics2DWorld()
{
    if (!_physics2DWorld)
    {
        _physics2DWorld = Physics2D::Physics2DWorld::Create();
    }
    return _physics2DWorld;
}

ECS::Entities &Scene::GetOrCreateEntities()
{
    if (!_entities)
    {
        auto entities = std::make_unique<ECS::Entities>();
        ECS::AddBuiltInSystems(*entities, _walkers->Guests());
        Plugins::AddPluginSystems(*entities);
#ifdef N2ENGINE_SCRIPTING_ENABLED
        Scripting::LuaSystems::Instance().AddTo(*entities);
#endif
        _entities = std::move(entities);
    }
    return *_entities;
}

void Scene::RunEntitySystems(const ECS::SystemStage stage, const float deltaTime) const
{
    if (_entities)
    {
        _entities->Run(stage, deltaTime, Jobs::WorkerPool::Shared());
    }
}

void Scene::ProcessDestroyed()
{
    std::vector<std::shared_ptr<GameObject>> markedObjects;

    while (!_markedForDestructionQueue.empty())
    {
        auto rootObject = _markedForDestructionQueue.front();
        _markedForDestructionQueue.pop();

        if (!rootObject || rootObject->_isMarkedForDestruction)
        {
            continue;
        }
        // Moved to another scene since it was queued: purging it here would detach its components from
        // that scene while it stayed one of its roots
        if (rootObject->GetScene() != this)
        {
            continue;
        }

        // Mark hierarchy and collect objects in one pass
        MarkHierarchyForDestruction(rootObject, markedObjects);
    }

    for (auto &obj : markedObjects)
    {
        CallOnDestroyForGameObject(obj);
    }
    PurgeMarked(markedObjects);
}

void Scene::PurgeMarked(const std::vector<std::shared_ptr<GameObject>> &markedObjects)
{
    // The destroyed roots leave the root list in one pass, whatever their number (markedObjects keeps them alive)
    std::vector<const GameObject *> destroyedRoots;
    for (const auto &obj : markedObjects)
    {
        if (!obj->GetParent())
        {
            destroyedRoots.push_back(obj.get());
        }
    }
    if (!destroyedRoots.empty())
    {
        std::ranges::sort(destroyedRoots, std::less<>{});
        std::erase_if(_rootGameObjects, [&destroyedRoots](const std::shared_ptr<GameObject> &root)
        {
            return std::ranges::binary_search(destroyedRoots, root.get(), std::less<>{});
        });
    }
    for (const auto &obj : markedObjects)
    {
        PurgeMarkedGameObject(obj);
    }
    CompactComponents();
}

void Scene::MarkHierarchyForDestruction(std::shared_ptr<GameObject> gameObject,
                                        std::vector<std::shared_ptr<GameObject>> &markedObjects)
{
    if (!gameObject || gameObject->_isMarkedForDestruction)
        return;

    // Mark this object
    gameObject->_isMarkedForDestruction = true;

    // Collect it immediately
    markedObjects.push_back(gameObject);

    // Recursively mark and collect all children
    auto children = gameObject->GetChildren(); // Copy to avoid iterator issues
    for (auto &child : children)
    {
        MarkHierarchyForDestruction(child, markedObjects);
    }
}

void Scene::CallOnDestroyForGameObject(std::shared_ptr<GameObject> gameObject, const bool attachedOnly)
{
    // Objects are already marked for destruction here, so ask whether they were active before that
    const bool wasActive = gameObject->IsActiveInHierarchyIgnoringDestruction();
    // A snapshot: the callbacks can add or remove this object's components, which invalidated the live
    // iteration; one removed (freed) before its turn is skipped
    for (Component *component : gameObject->SnapshotComponents())
    {
        // Runs OnDisable/OnDestroy exactly once, whichever teardown path gets here first.
        // attachedOnly (a dropped scene): a component that never attached here has nothing to undo
        // (asked once it is known to exist still)
        if (gameObject->OwnsComponent(component) && (!attachedOnly || IsAttachedHere(component)))
        {
            component->RunDestroyCallbacks(wasActive);
        }
    }
    // This scene's scheduler, not the loaded scene's: the object may belong to a scene being cleared
    _coroutineScheduler->StopAllCoroutines(gameObject.get());
}

void Scene::PurgeMarkedGameObject(const std::shared_ptr<GameObject> &gameObject)
{
    // Remove from the parent (a root has left the scene's list already, see ProcessDestroyed)
    if (const auto parent = gameObject->GetParent())
    {
        // Only remove if parent isn't also being destroyed
        if (!parent->_isMarkedForDestruction)
        {
            parent->RemoveChild(gameObject, false);
        }
    }

    // Detach from this scene (components out of _components, _sceneLights and the attach queue),
    // then release the components themselves
    gameObject->SetScene(nullptr);
    gameObject->Purge();
}

using json = nlohmann::json;

json Scene::Serialize() const
{
    json j;
    j["name"] = sceneName;

    json roots = json::array();
    for (const auto &root : _rootGameObjects)
    {
        roots.push_back(root->Serialize());
    }
    j["rootGameObjects"] = std::move(roots); // moved: copying the tree would recurse once per JSON level

    return j;
}

void Scene::Deserialize(const json &j)
{
    if (j.contains("name"))
    {
        sceneName = j["name"];
    }

    // Create reference resolver for this scene
    ReferenceResolver resolver;

    // Prefab links (nested prefabs, docs/serialization.html "Prefab links") are expanded before anything is built,
    // so every player, the server and the editor see the linked prefabs' objects. Data with no link is used as is.
    json expanded;
    const json *roots = j.contains("rootGameObjects") ? &j["rootGameObjects"] : nullptr;
    if (roots != nullptr && PrefabNesting::ContainsLinks(*roots))
    {
        expanded = JsonLimits::IterativeCopy(*roots);
        PrefabNesting::Expand(expanded, "Scene load");
        roots = &expanded;
    }

    // Phase 1: Deserialize all GameObjects and Components
    // This creates all objects and registers them with the resolver
    if (roots != nullptr)
    {
        for (const auto &rootJson : *roots)
        {
            auto root = GameObject::Deserialize(rootJson, &resolver);
            _rootGameObjects.push_back(root);
            root->SetScene(this);
        }
    }

    // Phase 2: Resolve all references
    // This fills in all the GameObject and Component references
    resolver.ResolveAll();
}

std::unique_ptr<Scene> Scene::FromJSON(const nlohmann::json &j, bool validate)
{
    // Data deeper than a scene may nest is refused before anything walks it (the error below dumps it, and
    // Deserialize and the component loaders recurse over it). A value built from text is walked without recursion.
    if (JsonLimits::SceneValueTooDeep(j))
    {
        Logger::Error("Failed to load scene: " + JsonLimits::SceneJsonTooDeepMessage());
        return nullptr;
    }
    if (validate)
    {
        if (!j.contains("name") || !j.contains("rootGameObjects") || !j["rootGameObjects"].is_array())
        {
            Logger::Error("Invalid scene json provided, missing name or rootGameObjects\n" + JsonLimits::IterativeDump(j));
            return nullptr;
        }
        // GameObjects being invalid will error if the Component type is not present in the resolver
    }
    auto scene = std::unique_ptr<Scene>(new Scene(""));
    try
    {
        scene->Deserialize(j);
    }
    catch (const std::exception &e)
    {
        // Malformed data (missing keys, wrong types) fails this load instead of aborting the engine
        Logger::Error(std::format("Failed to load scene: {}", e.what()));
        return nullptr;
    }
    return scene;
}

std::string Scene::GetResourceType() const
{
    return std::string(ResourceTypeName);
}

void Scene::CollectLightsRecursive(const std::shared_ptr<GameObject> &gameObject, std::vector<Rendering::Light *> &out)
{
    if (gameObject == nullptr || !gameObject->IsActiveInHierarchy())
    {
        return;
    }

    for (const auto light : gameObject->GetComponents<Rendering::Light>())
    {
        if (light && light->IsActive())
        {
            out.push_back(light);
        }
    }

    for (const auto &child : gameObject->GetChildren())
    {
        CollectLightsRecursive(child, out);
    }
}

Renderer::Common::SceneLightingData Scene::CollectLighting() const
{
    return CollectLighting(_editMode ? LightingSource::Hierarchy : LightingSource::Attached);
}

Renderer::Common::SceneLightingData Scene::CollectLighting(const LightingSource source) const
{
    using namespace Renderer::Common;

    SceneLightingData lighting;
    lighting.colorSpace = Rendering::RenderSettings::GetColorSpace();
    lighting.forceShaderEncode = Rendering::RenderSettings::GetForceShaderEncode();

    // The registered lights (attached ones), or, in edit mode, the ones the hierarchy holds
    std::vector<Rendering::Light *> hierarchyLights;
    if (source == LightingSource::Hierarchy)
    {
        for (const auto &root : _rootGameObjects)
        {
            CollectLightsRecursive(root, hierarchyLights);
        }
    }
    const std::vector<Rendering::Light *> &lights =
        source == LightingSource::Hierarchy ? hierarchyLights : _sceneLights;

    for (auto *light : lights)
    {
        if (!light || !light->IsActive())
        {
            continue;
        }

        switch (light->type)
        {
        case Rendering::LightType::Directional:
            {
                if (lighting.directionalLights.size() < SceneLightingData::MAX_DIRECTIONAL_LIGHTS)
                {
                    DirectionalLightData data;
                    data.direction = light->GetWorldDirection();
                    data.color = light->color;
                    data.intensity = light->intensity;
                    lighting.directionalLights.push_back(data);
                }
                break;
            }

        case Rendering::LightType::Point:
            {
                if (lighting.pointLights.size() < SceneLightingData::MAX_POINT_LIGHTS)
                {
                    PointLightData data;
                    data.position = light->GetWorldPosition();
                    data.color = light->color;
                    data.intensity = light->intensity;
                    data.range = light->range;
                    data.attenuation = light->attenuation;
                    lighting.pointLights.push_back(data);
                }
                break;
            }

        case Rendering::LightType::Spot:
            {
                if (lighting.spotLights.size() < SceneLightingData::MAX_SPOT_LIGHTS)
                {
                    SpotLightData data;
                    data.position = light->GetWorldPosition();
                    data.direction = light->GetWorldDirection();
                    data.color = light->color;
                    data.intensity = light->intensity;
                    data.range = light->range;
                    // Convert degrees to radians
                    data.innerConeAngle = light->innerConeAngle * (3.14159f / 180.0f);
                    data.outerConeAngle = light->outerConeAngle * (3.14159f / 180.0f);
                    lighting.spotLights.push_back(data);
                }
                break;
            }
        }
    }

    // If no lights in scene, add a default directional light
    if (lighting.directionalLights.empty() && lighting.pointLights.empty() && lighting.spotLights.empty())
    {
        if (!_hasWarnedNoLights)
        {
            Logger::Warn(std::format("No lights found in scene '{}'. Using default light.", sceneName));
            _hasWarnedNoLights = true;
        }

        DirectionalLightData defaultLight;
        defaultLight.direction = Math::Vector3{0.5f, -1.0f, 0.3f};
        defaultLight.color = Math::Vector3{1.0f, 1.0f, 1.0f};
        defaultLight.intensity = 0.8f;
        lighting.directionalLights.push_back(defaultLight);
    }

    return lighting;
}

Scheduling::CoroutineScheduler* Scene::GetCoroutineScheduler() const
{
    return _coroutineScheduler.get();
}

#include <algorithm>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <typeindex>
#include <typeinfo>
#include <memory>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/GameObject.hpp"
#include "engine/Component.hpp"
#include "engine/Layers.hpp"
#include "engine/Logger.hpp"
#include "engine/physics/ICollider.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/Positionable.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scheduling/CoroutineScheduler.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/JsonLimits.hpp"
#include "engine/serialization/ReferenceResolver.hpp"
// ReSharper disable once CppUnusedIncludeDirective
#include "engine/serialization/MathSerialization.hpp"

using namespace N2Engine;

GameObject::Ptr GameObject::Create(const std::string &name)
{
    return std::make_shared<GameObject>(name);
}

// GameObject starts active by default
GameObject::GameObject()
    : _name{"GameObject"},
      _positionable{nullptr} {}

GameObject::GameObject(std::string name)
    : _name(std::move(name)),
      _positionable{nullptr} {}

GameObject::~GameObject()
{
    // A scene that's destroyed first clears this pointer (Scene::~Scene), so it's always alive here
    if (_scene)
    {
        for (const auto &component : _components)
        {
            _scene->DetachComponent(component.get());
        }
        _scene->GetCoroutineScheduler()->StopAllCoroutines(this);
    }
}

void GameObject::Purge()
{
    // OnDestroy already ran in Scene::CallOnDestroyForGameObject; this only releases
    _isTornDown = true;
    _components.clear();
    _componentMap.clear();

    // Remove from parent
    if (auto parent = _parent.lock())
    {
        parent->RemoveChild(shared_from_this(), false);
    }

    // Clear children (they will handle their own cleanup)
    _children.clear();

    // Clear positionable
    _positionable.reset();
}

bool GameObject::IsActiveInHierarchy() const
{
    if (_isMarkedForDestruction)
    {
        return false;
    }

    if (_activeInHierarchyDirty)
    {
        UpdateActiveInHierarchyCache();
    }

    return _activeInHierarchyCached;
}

bool GameObject::IsActiveInHierarchyIgnoringDestruction() const
{
    if (!_isActive)
    {
        return false;
    }
    const auto parent = _parent.lock();
    return !parent || parent->IsActiveInHierarchyIgnoringDestruction();
}

void GameObject::UpdateActiveInHierarchyCache() const
{
    if (auto parent = _parent.lock())
    {
        _activeInHierarchyCached = _isActive && parent->IsActiveInHierarchy();
    }
    else
    {
        _activeInHierarchyCached = _isActive;
    }
    _activeInHierarchyDirty = false;
}

void GameObject::SetActive(bool active)
{
    if (_isActive == active)
    {
        return;
    }

    const bool wasActiveInHierarchy = IsActiveInHierarchy();
    _isActive = active;
    MarkActiveInHierarchyDirty();
    NotifyIfActiveChanged(wasActiveInHierarchy);
}

void GameObject::MarkActiveInHierarchyDirty() const
{
    // Every descendant caches its own answer, so all of them must recompute, not just direct children
    _activeInHierarchyDirty = true;
    for (const auto &child : _children)
    {
        child->MarkActiveInHierarchyDirty();
    }
}

void GameObject::NotifyIfActiveChanged(const bool wasActiveInHierarchy) const
{
    if (const bool nowActive = IsActiveInHierarchy(); nowActive != wasActiveInHierarchy)
    {
        NotifyActiveChanged(nowActive);
    }
}

void GameObject::NotifyActiveChanged(const bool nowActive) const
{
    // A scene opened for editing never attached its components: none was enabled, so none is disabled or
    // re-enabled (Scene::SetEditMode). The flags and caches already changed; only the callbacks are skipped.
    if (_scene != nullptr && _scene->IsEditMode())
    {
        return;
    }

    // A component's own _isActive is its enable flag; hierarchy state is IsActiveInHierarchy().
    // Only components that are enabled themselves see their effective state change.
    // Snapshots: a callback can add, remove or reparent, which invalidated the live iteration.
    for (Component *component : SnapshotComponents())
    {
        if (OwnsComponent(component) && component->_isActive && !component->_isMarkedForDestruction &&
            !component->_isRunningDestroyCallbacks)
        {
            nowActive ? component->OnEnable() : component->OnDisable();
        }
    }

    // Children that are inactive themselves stay inactive either way (skipping any a callback moved away)
    const std::vector<Ptr> children = _children;
    for (const auto &child : children)
    {
        if (child->_isActive && child->_parent.lock().get() == this)
        {
            child->NotifyActiveChanged(nowActive);
        }
    }
}

void GameObject::SetParent(Ptr parent, bool keepWorldPosition)
{
    if (parent.get() == this)
    {
        return;
    }

    auto oldParent = _parent.lock();
    if (oldParent == parent)
    {
        return;
    }

    // Refused before leaving the old parent: AddChild refuses it too, which used to leave this object
    // detached from its parent and not a root
    if (parent && parent->IsChildOf(shared_from_this()))
    {
        Logger::Warn(std::format("Can't make '{}' a child of its descendant '{}'", _name, parent->GetName()));
        return;
    }
    // Refused before leaving the old parent too, for the same reason
    if (parent && !parent->CanAddChild(shared_from_this()))
    {
        Logger::Warn(std::format("Can't make '{}' a child of '{}': the hierarchy would nest more than {} levels deep",
                                 _name, parent->GetName(), JsonLimits::MaxHierarchyDepth));
        return;
    }

    // Remove from old parent
    if (oldParent)
    {
        oldParent->DetachChild(shared_from_this(), keepWorldPosition);
    }

    // Add to new parent
    if (parent)
    {
        parent->AddChild(shared_from_this(), keepWorldPosition);
    }
    else
    {
        _parent.reset();
        MarkActiveInHierarchyDirty();

        if (_scene)
        {
            _scene->AddRootGameObject(shared_from_this());
        }
    }
}

void GameObject::AddChild(Ptr child, bool keepWorldPosition)
{
    if (!child || child.get() == this)
        return;

    // Parenting an ancestor under its own descendant would make a cycle
    if (IsChildOf(child))
    {
        Logger::Warn(std::format("Can't make '{}' a child of its descendant '{}'", child->GetName(), _name));
        return;
    }
    if (!CanAddChild(child))
    {
        Logger::Warn(std::format("Can't make '{}' a child of '{}': the hierarchy would nest more than {} levels deep",
                                 child->GetName(), _name, JsonLimits::MaxHierarchyDepth));
        return;
    }

    // A root object stops being a root: it used to stay in the scene's roots as well, so it was
    // updated, rendered and serialized twice and survived its parent's destruction.
    // Note: this edits the root list directly (as RemoveRootGameObject does), so reparenting a root from
    // inside a TraverseAll/TraverseUntil callback isn't supported.
    if (!child->_parent.lock() && child->_scene)
    {
        std::erase(child->_scene->_rootGameObjects, child);
    }

    // Remove from old parent
    if (auto oldParent = child->_parent.lock())
    {
        if (oldParent.get() == this)
            return; // Already our child
        oldParent->DetachChild(child, keepWorldPosition);
    }

    const bool childWasActive = child->IsActiveInHierarchy();

    // Handle transform parenting
    if (keepWorldPosition && child->HasPositionable() && HasPositionable())
    {
        // Store world transform before parenting
        auto childPositionable = child->GetPositionable();
        Math::Vector3 worldPos = childPositionable->GetPosition();
        Math::Quaternion worldRot = childPositionable->GetRotation();
        Math::Vector3 worldScale = childPositionable->GetScale();

        // Set up parent-child relationship first
        child->_parent = weak_from_this();
        _children.push_back(child);
        child->MarkActiveInHierarchyDirty();

        // Notify positionable of hierarchy change
        childPositionable->OnHierarchyChanged();

        // Restore world transform
        childPositionable->SetPosition(worldPos);
        childPositionable->SetRotation(worldRot);
        childPositionable->SetScale(worldScale);
    }
    else
    {
        // Set up parent-child relationship
        child->_parent = weak_from_this();
        _children.push_back(child);
        child->MarkActiveInHierarchyDirty();

        // Notify positionable of hierarchy change
        if (child->HasPositionable())
        {
            child->GetPositionable()->OnHierarchyChanged();
        }
    }

    // Update scene reference
    child->SetScene(_scene);

    // Parenting under an inactive object deactivates the child's subtree (and vice versa)
    child->NotifyIfActiveChanged(childWasActive);
}

bool GameObject::CanAddChild(const Ptr &child) const
{
    if (!child)
    {
        return true;
    }
    const std::size_t above = GetHierarchyDepth() + 1; // the levels from the root down to this object
    if (child->_children.empty())
    {
        return above + 1 <= JsonLimits::MaxHierarchyDepth; // the usual case: a leaf
    }
    // The height of the child's subtree (a leaf is 1), walked with a stack of its own, not by recursion
    std::vector<std::pair<const GameObject *, std::size_t>> pending;
    pending.emplace_back(child.get(), 1);
    while (!pending.empty())
    {
        const auto [object, level] = pending.back();
        pending.pop_back();
        if (above + level > JsonLimits::MaxHierarchyDepth)
        {
            return false;
        }
        for (const auto &grandChild : object->_children)
        {
            pending.emplace_back(grandChild.get(), level + 1);
        }
    }
    return true;
}

void GameObject::RemoveChild(Ptr child, bool keepWorldPosition)
{
    if (!child || child->_parent.lock().get() != this)
    {
        return;
    }

    // Destroy paths (Purge, Scene's purge) get here too; a destroyed child goes with its hierarchy
    if (child->_isMarkedForDestruction)
    {
        DetachChild(child, keepWorldPosition);
        return;
    }

    // Like Unity's SetParent(null). It used to stay in the scene without being under a root, so it kept
    // updating, Scene::Clear (which walks the roots) never tore it down, and after a scene switch its
    // scene pointer dangled. Its components stay attached: the scene doesn't change, so no second OnAttach.
    child->SetParent(nullptr, keepWorldPosition);
}

void GameObject::DetachChild(Ptr child, bool keepWorldPosition)
{
    if (!child)
    {
        return;
    }

    auto it = std::find(_children.begin(), _children.end(), child);
    if (it != _children.end())
    {
        const bool childWasActive = child->IsActiveInHierarchy();

        // Handle transform deparenting
        if (keepWorldPosition && child->HasPositionable() && HasPositionable())
        {
            // Store world transform before deparenting
            auto childPositionable = child->GetPositionable();
            Math::Vector3 worldPos = childPositionable->GetPosition();
            Math::Quaternion worldRot = childPositionable->GetRotation();
            Math::Vector3 worldScale = childPositionable->GetScale();

            // Remove parent-child relationship
            child->_parent.reset();
            child->MarkActiveInHierarchyDirty();
            _children.erase(it);

            // Notify positionable of hierarchy change
            childPositionable->OnHierarchyChanged();

            // Restore world transform
            childPositionable->SetPosition(worldPos);
            childPositionable->SetRotation(worldRot);
            childPositionable->SetScale(worldScale);
        }
        else
        {
            // Remove parent-child relationship
            child->_parent.reset();
            child->MarkActiveInHierarchyDirty();
            _children.erase(it);

            // Notify positionable of hierarchy change
            if (child->HasPositionable())
            {
                child->GetPositionable()->OnHierarchyChanged();
            }
        }

        child->NotifyIfActiveChanged(childWasActive);
    }
}

size_t GameObject::GetSiblingIndex() const
{
    const auto parent = _parent.lock();
    const std::vector<Ptr> *siblings = parent ? &parent->_children : (_scene ? &_scene->_rootGameObjects : nullptr);
    if (siblings == nullptr)
    {
        return 0;
    }
    const auto it = std::ranges::find_if(*siblings, [this](const Ptr &sibling) { return sibling.get() == this; });
    return it == siblings->end() ? 0 : static_cast<size_t>(it - siblings->begin());
}

void GameObject::SetSiblingIndex(const size_t index)
{
    const auto parent = _parent.lock();
    std::vector<Ptr> *siblings = parent ? &parent->_children : (_scene ? &_scene->_rootGameObjects : nullptr);
    if (siblings == nullptr)
    {
        return;
    }
    const auto it = std::ranges::find_if(*siblings, [this](const Ptr &sibling) { return sibling.get() == this; });
    if (it == siblings->end())
    {
        return;
    }

    const auto from = static_cast<size_t>(it - siblings->begin());
    const size_t to = std::min(index, siblings->size() - 1);
    if (from < to)
    {
        std::rotate(siblings->begin() + static_cast<std::ptrdiff_t>(from),
                    siblings->begin() + static_cast<std::ptrdiff_t>(from) + 1,
                    siblings->begin() + static_cast<std::ptrdiff_t>(to) + 1);
    }
    else if (to < from)
    {
        std::rotate(siblings->begin() + static_cast<std::ptrdiff_t>(to),
                    siblings->begin() + static_cast<std::ptrdiff_t>(from),
                    siblings->begin() + static_cast<std::ptrdiff_t>(from) + 1);
    }
}

GameObject::Ptr GameObject::GetChild(size_t index) const
{
    if (index < _children.size())
    {
        return _children[index];
    }
    return nullptr;
}

GameObject::Ptr GameObject::FindChild(const std::string &name) const
{
    for (const auto &child : _children)
    {
        if (child->GetName() == name)
        {
            return child;
        }
    }
    return nullptr;
}

GameObject::Ptr GameObject::FindChildRecursive(const std::string &name) const
{
    // Check direct children first
    for (const auto &child : _children)
    {
        if (child->GetName() == name)
        {
            return child;
        }
    }

    // Check children's children recursively (the depth is bounded, see CanAddChild)
    for (const auto &child : _children)
    {
        auto found = child->FindChildRecursive(name);
        if (found)
        {
            return found;
        }
    }

    return nullptr;
}

Positionable* GameObject::GetPositionable() const
{
    return _positionable.get();
}

void GameObject::CreatePositionable()
{
    if (!_positionable)
    {
        _positionable = std::make_unique<Positionable>(*this);
    }
}

bool GameObject::HasPositionable() const
{
    return _positionable != nullptr;
}

Component* GameObject::GetComponent(const std::type_index &type) const
{
    if (const auto it = _componentMap.find(type); it != _componentMap.end())
    {
        return it->second;
    }
    return nullptr;
}

bool GameObject::RemoveComponent(const std::type_index &type)
{
    const auto it = _componentMap.find(type);
    return it != _componentMap.end() && RemoveComponent(it->second);
}

Component *GameObject::AddComponent(std::unique_ptr<Component> component)
{
    if (component == nullptr)
    {
        return nullptr;
    }
    // Made for another object: its _gameObject would point there
    if (&component->GetGameObject() != this)
    {
        return nullptr;
    }
    Component *added = component.get();

    // As AddComponent<T>: the first of a type is the one GetComponent finds, and an object already in a scene
    // queues the component for attaching there
    _componentMap.emplace(std::type_index(typeid(*added)), added);
    _components.push_back(std::move(component));
    if (_scene != nullptr)
    {
        _scene->AddComponentToAttachQueue(added);
    }
    return added;
}

bool GameObject::RemoveComponent(Component *component)
{
    const auto vecIt = std::ranges::find_if(_components, [component](const std::unique_ptr<Component> &ptr)
    {
        return ptr.get() == component;
    });
    if (!component || vecIt == _components.end())
    {
        return false;
    }
    // Removed from its own OnDisable/OnDestroy (or one run by a destroy in progress): whoever started that
    // teardown finishes it once the callbacks return. Freeing it here freed it under that caller.
    if (component->_isRunningDestroyCallbacks)
    {
        return false;
    }

    if (_scene != nullptr && _scene->IsEditMode())
    {
        // A scene opened for editing never attached its components (no OnEnable, OnAttach), so they get no
        // OnDisable/OnDestroy either: a script's callbacks must not run because someone removed a component. And
        // nothing may keep a raw pointer to it, since the editor can put it back (undo).
        component->_isMarkedForDestruction = true;
        _scene->TraverseAll([component](const std::shared_ptr<GameObject> &object)
        {
            for (const auto &other : object->GetAllComponents())
            {
                if (other.get() != component)
                {
                    other->ForgetComponent(component);
                }
            }
        });
    }
    else
    {
        component->RunDestroyCallbacks(IsActiveInHierarchyIgnoringDestruction());
    }
    const std::type_index componentType = typeid(*component);

    // The scene keeps raw pointers to attached components; drop them before the component is freed
    if (_scene)
    {
        _scene->DetachComponent(component);
    }

    // The map points at the first of each type; only its removal changes what GetComponent finds
    const auto mapIt = _componentMap.find(componentType);
    const bool wasMapped = mapIt != _componentMap.end() && mapIt->second == component;
    if (wasMapped)
    {
        _componentMap.erase(mapIt);
    }

    // Found again: a destroy callback may have changed the vector
    std::erase_if(_components, [component](const std::unique_ptr<Component> &ptr) { return ptr.get() == component; });

    if (wasMapped)
    {
        for (const auto &remaining : _components)
        {
            if (std::type_index(typeid(*remaining)) == componentType)
            {
                _componentMap.emplace(componentType, remaining.get());
                break;
            }
        }
    }

    return true;
}

void GameObject::RemoveAllComponents()
{
    const bool wasActive = IsActiveInHierarchyIgnoringDestruction();
    // A snapshot: the callbacks can add or remove components, which invalidated the live iteration
    for (Component *component : SnapshotComponents())
    {
        if (OwnsComponent(component))
        {
            component->RunDestroyCallbacks(wasActive);
        }
    }

    // Everything goes, including components a callback added, except any whose own callbacks are still
    // running (this was called from one of them): their teardown frees them once it returns
    std::vector<std::unique_ptr<Component>> released;
    for (auto &component : _components)
    {
        if (!component->_isRunningDestroyCallbacks)
        {
            if (_scene)
            {
                _scene->DetachComponent(component.get());
            }
            released.push_back(std::move(component));
        }
    }
    std::erase(_components, nullptr);

    _componentMap.clear();
    for (const auto &remaining : _components)
    {
        _componentMap.emplace(std::type_index(typeid(*remaining)), remaining.get());
    }
}

size_t GameObject::GetComponentCount() const
{
    return _components.size();
}

std::vector<Component *> GameObject::SnapshotComponents() const
{
    std::vector<Component *> snapshot;
    snapshot.reserve(_components.size());
    for (const auto &component : _components)
    {
        snapshot.push_back(component.get());
    }
    return snapshot;
}

bool GameObject::OwnsComponent(const Component *component) const
{
    return std::ranges::any_of(_components, [component](const std::unique_ptr<Component> &owned)
    {
        return owned.get() == component;
    });
}

void GameObject::SetScene(Scene *scene)
{
    if (_scene != scene)
    {
        // Leaving a scene: it must forget these components before they're freed or re-homed, and its
        // scheduler must drop this object's coroutines (it keys them by GameObject*)
        if (_scene)
        {
            for (const auto &component : _components)
            {
                _scene->DetachComponent(component.get());
            }
            _scene->GetCoroutineScheduler()->StopAllCoroutines(this);
        }

        _scene = scene;

        // Joining a scene: attach on its next ProcessAttachQueue. An unchanged scene (e.g. reparenting
        // within it) doesn't re-queue, so components aren't attached twice.
        if (_scene)
        {
            for (const auto &component : _components)
            {
                _scene->AddComponentToAttachQueue(component.get());
            }
        }
    }

    // Recursively set scene for children (the tree is at most JsonLimits::MaxHierarchyDepth levels deep, see CanAddChild)
    for (const auto &child : _children)
    {
        child->SetScene(scene);
    }
}

void GameObject::Destroy()
{
    if (_scene != nullptr)
    {
        // Don't set _isMarkedForDestruction here: ProcessDestroyed treats a marked object as already
        // handled and skips it, so marking first meant Destroy() never destroyed anything
        _scene->DestroyGameObject(shared_from_this());
    }
    else
    {
        // Not in a scene, so its components were never attached; just flag it as gone
        _isMarkedForDestruction = true;
        _isTornDown = true;
    }
}

bool GameObject::IsDestroyed() const
{
    return _isMarkedForDestruction;
}

// Coroutines run on the object's own scene, which may not be the loaded one (or may not exist)
Scheduling::Coroutine* GameObject::StartCoroutine(std::generator<N2Engine::Scheduling::ICoroutineWait> &&coroutine)
{
    if (!_scene)
    {
        Logger::Warn(std::format("StartCoroutine on '{}', which isn't in a scene", _name));
        return nullptr;
    }
    return _scene->GetCoroutineScheduler()->StartCoroutine(this, std::move(coroutine));
}

bool GameObject::StopCoroutine(Scheduling::Coroutine *coroutine)
{
    return _scene && _scene->GetCoroutineScheduler()->StopCoroutine(this, coroutine);
}

void GameObject::StopAllCoroutines()
{
    if (_scene)
    {
        _scene->GetCoroutineScheduler()->StopAllCoroutines(this);
    }
}

// Utility methods
bool GameObject::IsChildOf(const Ptr &potentialParent) const
{
    if (!potentialParent)
        return false;

    auto currentParent = _parent.lock();
    while (currentParent)
    {
        if (currentParent == potentialParent)
            return true;
        currentParent = currentParent->_parent.lock();
    }
    return false;
}

bool GameObject::IsParentOf(const Ptr &potentialChild)
{
    return potentialChild ? potentialChild->IsChildOf(shared_from_this()) : false;
}

std::vector<GameObject::Ptr> GameObject::GetChildrenRecursive() const
{
    std::vector<Ptr> result;

    for (const auto &child : _children)
    {
        result.push_back(child);

        // Get children's children recursively (the depth is bounded, see CanAddChild)
        auto grandChildren = child->GetChildrenRecursive();
        result.insert(result.end(), grandChildren.begin(), grandChildren.end());
    }

    return result;
}

GameObject::Ptr GameObject::GetRoot()
{
    GameObject::Ptr current = shared_from_this();
    auto parent = current->_parent.lock();

    while (parent)
    {
        current = parent;
        parent = current->_parent.lock();
    }

    return current;
}

size_t GameObject::GetHierarchyDepth() const
{
    size_t depth = 0;
    auto parent = _parent.lock();

    while (parent)
    {
        depth++;
        parent = parent->_parent.lock();
    }

    return depth;
}

std::string GameObject::GetHierarchyPath() const
{
    std::vector<std::string> names;
    auto current = shared_from_this();

    while (current)
    {
        names.push_back(current->GetName());
        current = current->_parent.lock();
    }

    if (names.empty())
        return "";

    // Reverse to get root-to-this order
    std::reverse(names.begin(), names.end());

    std::string path = names[0];
    for (size_t i = 1; i < names.size(); ++i)
    {
        path += "/" + names[i];
    }

    return path;
}

void GameObject::SetActiveRecursive(bool active)
{
    SetActive(active);

    for (auto &child : _children)
    {
        child->SetActiveRecursive(active);
    }
}

void GameObject::SetLayer(const int layer)
{
    const int clamped = Layers::Clamp(layer, _name);
    if (clamped == _layer)
    {
        return;
    }
    _layer = clamped;

    // Each collider moves its own shapes (on its own body, or the object's Rigidbody's)
    for (const auto &component : _components)
    {
        if (auto *collider = dynamic_cast<Physics::ICollider *>(component.get()); collider && !collider->IsDestroyed())
        {
            collider->OnLayerChanged();
        }
        else if (auto *collider2D = dynamic_cast<Physics2D::Collider2D *>(component.get()); collider2D && !collider2D->IsDestroyed())
        {
            collider2D->OnLayerChanged();
        }
    }
}

void GameObject::SetLayerRecursive(const int layer)
{
    SetLayer(layer);

    for (const auto &child : _children)
    {
        child->SetLayerRecursive(layer);
    }
}

// Static utility methods
GameObject::Ptr GameObject::FindGameObjectByName(const std::string &name, Scene *scene)
{
    return scene ? scene->FindGameObject(name) : nullptr;
}

GameObject::Ptr GameObject::FindGameObjectWithTag(const std::string &tag, Scene *scene)
{
    return scene ? scene->FindGameObjectWithTag(tag) : nullptr;
}

std::vector<GameObject::Ptr> GameObject::FindGameObjectsWithTag(const std::string &tag, Scene *scene)
{
    return scene ? scene->FindGameObjectsWithTag(tag) : std::vector<Ptr>{};
}

std::vector<GameObject::Ptr> GameObject::FindGameObjectsByTag(const std::string &tag, Scene *scene)
{
    return FindGameObjectsWithTag(tag, scene);
}

using json = nlohmann::json;

json GameObject::Serialize() const
{
    // The recursion over the children is all this frame holds. The tree is at most JsonLimits::MaxHierarchyDepth
    // levels deep (Deserialize, SetParent and AddChild refuse more), so it can't overflow the stack.
    json j = SerializeSelf();
    json children = json::array();
    for (const auto &child : _children)
    {
        children.push_back(child->Serialize());
    }
    j["children"] = std::move(children);
    return j;
}

json GameObject::SerializeSelf() const
{
    json j;

    // Serialize Asset base class (UUID)
    j["uuid"] = GetUUID().ToString();

    // GameObject-specific data
    j["name"] = _name;
    j["tag"] = _tag;
    j["layer"] = _layer;
    j["isActive"] = _isActive;
    if (_prefabReference.has_value())
    {
        j["prefabReference"] = _prefabReference->ToString();
    }
    if (_prefabLinked)
    {
        j["prefabLinked"] = true;
    }
    if (_prefabLink.has_value())
    {
        j["prefabLink"] = _prefabLink->ToString();
    }
    if (_prefabSource.has_value())
    {
        j["prefabSource"] = _prefabSource->ToString();
    }

    // Positionable (optional)
    if (HasPositionable())
    {
        j["positionable"] = GetPositionable()->Serialize();
    }

    // Components
    json components = json::array();
    for (const auto &component : _components)
    {
        json compJson;
        compJson["type"] = component->GetTypeName();
        compJson["data"] = component->Serialize();
        if (const auto &source = component->GetPrefabSource(); source.has_value())
        {
            compJson["prefabSource"] = source->ToString();
        }
        components.push_back(std::move(compJson));
    }
    // Moved, not copied: a copy recurses once per JSON level, and a component's data can nest deep
    j["components"] = std::move(components);

    return j;
}

GameObject::Ptr GameObject::Deserialize(const json &j, ReferenceResolver *resolver)
{
    return DeserializeAt(j, resolver, 1);
}

GameObject::Ptr GameObject::DeserializeAt(const json &j, ReferenceResolver *resolver, const std::size_t depth)
{
    // Scene and prefab data is untrusted (a client's, or a file's): a chain of "children" 100 000 deep would
    // overflow the stack, so a hierarchy deeper than the cap fails the load. The callers turn the throw into a
    // failed load (Scene::FromJSON, Prefab::Deserialize, InstantiatePrefab); the objects built so far are released
    // as it unwinds, and the resolver holds only pointers to them that its owner drops with it.
    if (depth > JsonLimits::MaxHierarchyDepth)
    {
        throw std::invalid_argument(
            std::format("the GameObject hierarchy nests more than {} levels deep", JsonLimits::MaxHierarchyDepth));
    }
    auto go = DeserializeSelf(j, resolver);

    // Deserialize Children (recursive)
    if (j.contains("children"))
    {
        for (const auto &childJson : j["children"])
        {
            const auto child = DeserializeAt(childJson, resolver, depth + 1);
            go->AddChild(child, false); // Don't keep world position during load
        }
    }

    return go;
}

GameObject::Ptr GameObject::DeserializeSelf(const json &j, ReferenceResolver *resolver)
{
    // Create GameObject with UUID. Required keys use at(): const operator[] on a missing key is an
    // assertion/UB in nlohmann, while at() throws, which Scene::FromJSON turns into a failed load.
    Math::UUID uuid = j.at("uuid").get<Math::UUID>();
    auto go = std::make_shared<GameObject>(j.at("name").get<std::string>());
    go->_uuid = uuid; // Restore original UUID

    // Register this GameObject in the resolver
    if (resolver)
    {
        resolver->RegisterGameObject(uuid, go.get());
    }

    // Optional (data written before tags existed has none): such objects keep the default tag
    if (const auto tag = j.find("tag"); tag != j.end() && !tag->is_null())
    {
        go->_tag = tag->get<std::string>(); // a non-string tag throws, like any malformed field
    }

    // Optional too (missing means Default). Stored as an index, so renaming a layer doesn't break scenes.
    if (const auto layer = j.find("layer"); layer != j.end() && !layer->is_null())
    {
        // A non-integer layer is malformed like any other field; an integer out of range is clamped
        if (!layer->is_number_integer())
        {
            throw std::invalid_argument(std::format("GameObject '{}': \"layer\" must be an integer", go->_name));
        }
        // A huge unsigned value would wrap as int64; anything past the last layer clamps the same way
        const int64_t value = layer->is_number_unsigned()
                                  ? static_cast<int64_t>(std::min<uint64_t>(layer->get<uint64_t>(), Layers::Count))
                                  : layer->get<int64_t>();
        go->_layer = Layers::Clamp(value, go->_name);
    }

    if (j.contains("isActive"))
    {
        go->_isActive = j["isActive"];
    }

    if (j.contains("prefabReference"))
    {
        go->_prefabReference = j["prefabReference"].get<Math::UUID>();
    }
    // Nested prefab marks (PrefabNesting::Expand writes them); optional, a malformed one is dropped
    if (const auto linked = j.find("prefabLinked"); linked != j.end() && linked->is_boolean())
    {
        go->_prefabLinked = linked->get<bool>();
    }
    if (const auto link = j.find("prefabLink"); link != j.end() && link->is_string())
    {
        go->_prefabLink = Math::UUID::FromString(link->get<std::string>());
    }
    if (const auto source = j.find("prefabSource"); source != j.end() && source->is_string())
    {
        go->_prefabSource = Math::UUID::FromString(source->get<std::string>());
    }

    // Deserialize Positionable
    if (j.contains("positionable"))
    {
        go->CreatePositionable();
        go->_positionable->Deserialize(j["positionable"]);
    }

    // Deserialize Components
    if (j.contains("components"))
    {
        for (const auto &compJson : j["components"])
        {
            const std::string typeName = compJson.at("type").get<std::string>();
            const json &data = compJson.at("data");

            // A native plugin's component whose plugin isn't loaded comes back as one that keeps its data
            if (auto component = ComponentRegistry::Instance().CreateForData(typeName, *go))
            {
                if (resolver && data.contains("uuid"))
                {
                    Math::UUID compUUID = data.at("uuid").get<Math::UUID>();
                    resolver->RegisterComponent(compUUID, component.get());
                }

                component->Deserialize(data, resolver);
                if (const auto source = compJson.find("prefabSource"); source != compJson.end() && source->is_string())
                {
                    component->SetPrefabSource(Math::UUID::FromString(source->get<std::string>()));
                }

                auto *rawPtr = component.get();
                std::type_index typeIdx(typeid(*rawPtr));

                go->_components.push_back(std::move(component));
                go->_componentMap.emplace(typeIdx, rawPtr); // the first of a type stays the one GetComponent finds
            }
            else
            {
                // Was skipped silently, so a component missing REGISTER_COMPONENT vanished on every load
                Logger::Warn(std::format("Unknown component type '{}' on '{}' was not loaded", typeName, go->_name));
            }
        }
    }

    return go;
}

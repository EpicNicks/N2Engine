#include <vector>
#include <memory>

#include "engine/Positionable.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/serialization/MathSerialization.hpp"

#include "engine/physics/Rigidbody.hpp"
#include "engine/physics/ICollider.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/physics2d/SoftBody2D.hpp"
#include "engine/sceneManagement/Scene.hpp"

using namespace N2Engine;
using namespace N2Engine::Math;

Positionable::Positionable(GameObject &gameObject)
    : _gameObject(gameObject)
{
    // Initialize with identity transform
    _localTransform = Transform::Identity();
}

void Positionable::SetLocalPosition(const Math::Vector3 &position)
{
    if (_localTransform.GetPosition() != position)
    {
        _localTransform.SetPosition(position);
        MarkGlobalTransformDirty();
    }
}

void Positionable::SetLocalRotation(const Math::Quaternion &rotation)
{
    if (_localTransform.GetRotation() != rotation)
    {
        _localTransform.SetRotation(rotation);
        MarkGlobalTransformDirty();
    }
}

void Positionable::SetLocalScale(const Math::Vector3 &scale)
{
    if (_localTransform.GetScale() != scale)
    {
        _localTransform.SetScale(scale);
        MarkGlobalTransformDirty();
    }
}

Vector3 Positionable::GetPosition() const
{
    if (_globalTransformDirty)
    {
        UpdateGlobalTransform();
    }
    return _cachedGlobalTransform.GetPosition();
}

Quaternion Positionable::GetRotation() const
{
    if (_globalTransformDirty)
    {
        UpdateGlobalTransform();
    }
    return _cachedGlobalTransform.GetRotation();
}

Vector3 Positionable::GetScale() const
{
    if (_globalTransformDirty)
    {
        UpdateGlobalTransform();
    }
    return _cachedGlobalTransform.GetScale();
}

void Positionable::SetPosition(const Math::Vector3 &position)
{
    auto parentPositionable = GetParentPositionable();
    if (parentPositionable)
    {
        // Convert world position to local space
        Math::Vector3 localPos = parentPositionable->InverseTransformPoint(position);
        SetLocalPosition(localPos);
    }
    else
    {
        SetLocalPosition(position);
    }
}

void Positionable::SetRotation(const Math::Quaternion &rotation)
{
    auto parentPositionable = GetParentPositionable();
    if (parentPositionable)
    {
        // Convert world rotation to local space
        Math::Quaternion parentRotation = parentPositionable->GetRotation();
        Math::Quaternion localRot = parentRotation.Inverse() * rotation;
        SetLocalRotation(localRot);
    }
    else
    {
        SetLocalRotation(rotation);
    }
}

void Positionable::SetScale(const Math::Vector3 &scale)
{
    auto parentPositionable = GetParentPositionable();
    if (parentPositionable)
    {
        // Convert world scale to local space
        const Math::Vector3 parentScale = parentPositionable->GetScale();
        const Math::Vector3 currentLocal = GetLocalScale();
        // A zero parent axis collapses every child scale on it; keep the current local value there
        // instead of dividing by zero (which produced NaN)
        const auto toLocal = [](float world, float parent, float current)
        {
            return parent != 0.0f ? world / parent : current;
        };
        SetLocalScale(Math::Vector3{
            toLocal(scale.x, parentScale.x, currentLocal.x),
            toLocal(scale.y, parentScale.y, currentLocal.y),
            toLocal(scale.z, parentScale.z, currentLocal.z)});
    }
    else
    {
        SetLocalScale(scale);
    }
}

void Positionable::SetLocalPositionAndRotation(const Math::Vector3 &position, const Math::Quaternion &rotation)
{
    bool changed = false;
    if (_localTransform.GetPosition() != position)
    {
        _localTransform.SetPosition(position);
        changed = true;
    }
    if (_localTransform.GetRotation() != rotation)
    {
        _localTransform.SetRotation(rotation);
        changed = true;
    }

    if (changed)
    {
        MarkGlobalTransformDirty();
    }
}

Vector3 Positionable::GetForward() const
{
    return GetRotation() * Vector3::Forward;
}

Vector3 Positionable::GetBack() const
{
    return GetRotation() * Vector3::Back;
}

Vector3 Positionable::GetLeft() const
{
    return GetRotation() * Vector3::Left;
}

Vector3 Positionable::GetRight() const
{
    return GetRotation() * Vector3::Right;
}

Vector3 Positionable::GetUp() const
{
    return GetRotation() * Vector3::Up;
}

Vector3 Positionable::GetDown() const
{
    return GetRotation() * Vector3::Down;
}

void Positionable::NotifyPhysicsComponents() const
{
    if (!_gameObject.MayHavePhysicsComponents())
    {
        return;
    }
    // Looked up each time: a cached pointer dangled once the Rigidbody was removed
    if (const auto *rigidbody = _gameObject.GetComponent<Physics::Rigidbody>(); rigidbody && !rigidbody->IsDestroyed())
    {
        rigidbody->OnTransformChanged();
    }
    else
    {
        _gameObject.ForEachComponent<Physics::ICollider>([](const auto &collider) { collider.OnTransformChanged(); });
    }

    // Without a 2D world nothing here can have a 2D body, so a 3D game skips these lookups
    const Scene *scene = _gameObject.GetScene();
    if (!scene || !scene->GetPhysics2DWorld())
    {
        return;
    }
    if (const auto *soft = _gameObject.GetComponent<Physics2D::SoftBody2D>(); soft && !soft->IsDestroyed())
    {
        soft->OnTransformChanged();
    }
    if (const auto *rigidbody = _gameObject.GetComponent<Physics2D::Rigidbody2D>(); rigidbody && !rigidbody->IsDestroyed())
    {
        rigidbody->OnTransformChanged();
    }
    else
    {
        _gameObject.ForEachComponent<Physics2D::Collider2D>([](const auto &collider) { collider.OnTransformChanged(); });
    }
}

void Positionable::SetPositionAndRotation(const Math::Vector3 &position, const Math::Quaternion &rotation)
{
    if (auto parentPositionable = GetParentPositionable())
    {
        const Vector3 localPos = parentPositionable->InverseTransformPoint(position);
        const Quaternion parentRot = parentPositionable->GetRotation();
        const Quaternion localRot = parentRot.Inverse() * rotation;
        SetLocalPositionAndRotation(localPos, localRot);
    }
    else
    {
        SetLocalPositionAndRotation(position, rotation);
    }
}

void Positionable::SetLocalTransform(const Transform &transform)
{
    if (_localTransform != transform)
    {
        _localTransform = transform;
        MarkGlobalTransformDirty();
    }
}

void Positionable::SetLocalExactly(const Math::Vector3 &position, const Math::Quaternion &rotation, const Math::Vector3 &scale)
{
    if (_localTransform.SetExactly(position, rotation, scale))
    {
        MarkGlobalTransformDirty();
    }
}

const Transform &Positionable::GetLocalTransform() const
{
    return _localTransform;
}

const Transform &Positionable::GetGlobalTransform() const
{
    if (_globalTransformDirty)
    {
        UpdateGlobalTransform();
    }
    return _cachedGlobalTransform;
}

void Positionable::MarkGlobalTransformDirty() const
{
    if (!_globalTransformDirty)
    {
        _globalTransformDirty = true;
        _hierarchyVersion++;
    }

    // After the flag is set, so physics reads the new pose (it used to read the stale cached one), and on
    // every change: a second move before anything read the transform used to never reach physics at all.
    // Children are walked every time for the same reason.
    NotifyPhysicsComponents();
    MarkChildrenGlobalTransformDirty();
}

void Positionable::MarkChildrenGlobalTransformDirty() const
{
    for (const auto &child : _gameObject.GetChildren())
    {
        if (auto childPositionable = child->GetPositionable())
        {
            childPositionable->MarkGlobalTransformDirty();
        }
    }
}

void Positionable::UpdateGlobalTransform() const
{
    _cachedGlobalTransform = CalculateGlobalTransform();
    _globalTransformDirty = false;
    _globalTransformValid = true;
    _cachedHierarchyVersion = _hierarchyVersion;
}

Transform Positionable::CalculateGlobalTransform() const
{
    if (auto parentPositionable = GetParentPositionable())
    {
        // Combine parent's global transform with our local transform
        const Transform &parentGlobal = parentPositionable->GetGlobalTransform();
        return Transform::Combine(parentGlobal, _localTransform);
    }
    else
    {
        // No parent, so local transform IS the global transform
        return _localTransform;
    }
}

Positionable* Positionable::GetParentPositionable() const
{
    if (const auto parent = _gameObject.GetParent())
    {
        return parent->GetPositionable();
    }
    return nullptr;
}

Positionable::Matrix4 Positionable::GetLocalToWorldMatrix() const
{
    return GetGlobalTransform().GetMatrix();
}

const Positionable::Matrix4 &Positionable::GetWorldMatrix() const
{
    return GetGlobalTransform().GetMatrix();
}

Positionable::Matrix4 Positionable::GetWorldToLocalMatrix() const
{
    return GetLocalToWorldMatrix().inverse();
}

Vector3 Positionable::TransformPoint(const Math::Vector3 &point) const
{
    Matrix4 matrix = GetLocalToWorldMatrix();
    return matrix.TransformPoint(point);
}

Vector3 Positionable::TransformDirection(const Math::Vector3 &direction) const
{
    const Transform &global = GetGlobalTransform();
    return global.GetRotation() * direction;
}

Vector3 Positionable::InverseTransformPoint(const Math::Vector3 &point) const
{
    Matrix4 matrix = GetWorldToLocalMatrix();
    return matrix.TransformPoint(point);
}

Vector3 Positionable::InverseTransformDirection(const Math::Vector3 &direction) const
{
    const Transform &global = GetGlobalTransform();
    return global.GetRotation().Inverse() * direction;
}

void Positionable::OnHierarchyChanged() const
{
    MarkGlobalTransformDirty();
}

bool Positionable::IsGlobalTransformDirty() const
{
    return _globalTransformDirty;
}

using json = nlohmann::json;

json Positionable::Serialize() const
{
    json j;

    // Much simpler now - nlohmann::json knows how to serialize these types
    j["localPosition"] = GetLocalPosition();
    j["localRotation"] = GetLocalRotation();
    j["localScale"] = GetLocalScale();

    return j;
}

void Positionable::Deserialize(const json &j)
{
    if (j.contains("localPosition"))
    {
        SetLocalPosition(j["localPosition"].get<Math::Vector3>());
    }

    if (j.contains("localRotation"))
    {
        SetLocalRotation(j["localRotation"].get<Math::Quaternion>());
    }

    if (j.contains("localScale"))
    {
        SetLocalScale(j["localScale"].get<Math::Vector3>());
    }
}
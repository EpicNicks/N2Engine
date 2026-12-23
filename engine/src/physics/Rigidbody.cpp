#include <algorithm>
#include <format>
#include <string_view>

#include "engine/physics/Rigidbody.hpp"
#include "engine/physics/ICollider.hpp"
#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Logger.hpp"
#include "engine/physics/PhysicsHandle.hpp"

#include "engine/common/ScriptUtils.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

namespace N2Engine::Physics
{
    Rigidbody::Rigidbody(GameObject &gameObject)
        : SerializableComponent(gameObject),
          _handle(INVALID_PHYSICS_HANDLE)
    {
        // Here and not in OnAttach, so GetPositionable() works as soon as AddComponent returns
        gameObject.CreatePositionable();
        gameObject.NotePhysicsComponent();
        RegisterMember(NAMEOF(_bodyType), _bodyType);
        RegisterMember(NAMEOF(_mass), _mass);
        RegisterMember(NAMEOF(_gravityEnabled), _gravityEnabled);
    }

    std::string Rigidbody::GetTypeName() const
    {
        return NAMEOF(Rigidbody);
    }

    void Rigidbody::OnAttach()
    {
        if (_initialized)
            return;

        auto *backend = Application::GetInstance().Get3DPhysicsBackend();
        if (!backend)
        {
            Logger::Warn("Physics backend not available - Rigidbody disabled");
            return;
        }

        const Positionable *positionable = GetGameObject().GetPositionable();

        // Create physics body based on type
        if (_bodyType == BodyType::Dynamic || _bodyType == BodyType::Kinematic)
        {
            _handle = backend->CreateDynamicBody(
                positionable->GetPosition(),
                positionable->GetRotation(),
                _mass,
                this, // Pass this component as the rigidbody pointer
                _bodyType == BodyType::Kinematic);

            if (_handle.IsValid())
            {
                Logger::Info(std::format("Created dynamic Rigidbody for GameObject: {}", GetGameObject().GetName()));
            }
        }
        else // BodyType::Static
        {
            _handle = backend->CreateStaticBody(
                positionable->GetPosition(),
                positionable->GetRotation(),
                this);

            if (_handle.IsValid())
            {
                Logger::Info(std::format("Created static Rigidbody for GameObject: {}", GetGameObject().GetName()));
            }
        }

        if (!_handle.IsValid())
        {
            Logger::Error(std::format("Failed to create physics body for GameObject: {}", GetGameObject().GetName()));
            return;
        }

        // Apply initial settings (only for dynamic bodies)
        if (_bodyType == BodyType::Dynamic)
        {
            backend->SetGravityEnabled(_handle, _gravityEnabled);
        }

        // Attached while disabled or on an inactive object: the body waits out of the scene until enabled
        if (!IsActive())
        {
            backend->SetBodyEnabled(_handle, false);
        }

        _initialized = true;
        _attachedType = _bodyType;
        const auto colliders = GetGameObject().GetComponents<ICollider>();
        for (const auto &collider : colliders)
        {
            collider->OnAttach();
        }

        // Last: the shapes have given the body its mass. Zero is what a new body has.
        if (_bodyType == BodyType::Dynamic)
        {
            if (_pendingVelocity != Math::Vector3::Zero)
            {
                backend->SetVelocity(_handle, _pendingVelocity);
            }
            if (_pendingAngularVelocity != Math::Vector3::Zero)
            {
                backend->SetAngularVelocity(_handle, _pendingAngularVelocity);
            }
        }
        _pendingVelocity = Math::Vector3::Zero;
        _pendingAngularVelocity = Math::Vector3::Zero;
    }

    void Rigidbody::DestroyPhysicsBody()
    {
        if (!_handle.IsValid())
            return;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->DestroyBody(_handle);
            Logger::Info(std::format("Destroyed Rigidbody for GameObject: {}", GetGameObject().GetName()));
        }

        _handle = Physics::INVALID_PHYSICS_HANDLE;
        _initialized = false;
    }

    void Rigidbody::OnDestroy()
    {
        const bool hadBody = _handle.IsValid();
        DestroyPhysicsBody();

        // Like Unity: colliders that remain after the Rigidbody is removed become static colliders
        // (re-attaching gives each its own static body). Skipped when the whole object is being
        // destroyed, since its colliders are about to go too.
        if (!hadBody || GetGameObject().IsDestroyed())
            return;

        for (auto *collider : GetGameObject().GetComponents<ICollider>())
        {
            if (!collider->IsDestroyed())
            {
                collider->OnAttach();
            }
        }
    }

    void Rigidbody::OnEnable()
    {
        SetBodyEnabled(IsActive());
    }

    void Rigidbody::OnDisable()
    {
        // Also the first step of teardown (OnDestroy follows), when IsActive may still be true
        SetBodyEnabled(false);
    }

    void Rigidbody::OnActiveFlagChanged()
    {
        SetBodyEnabled(IsActive());
    }

    void Rigidbody::SetBodyEnabled(const bool enabled) const
    {
        if (!_handle.IsValid())
            return;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->SetBodyEnabled(_handle, enabled);
        }
    }

    void Rigidbody::SetBodyType(BodyType type)
    {
        if (_bodyType == type)
            return;

        // If already initialized, we need to recreate the body
        if (_initialized)
        {
            Logger::Warn("Changing body type requires recreating physics body");
            // Not OnDestroy: that would move the colliders onto static bodies, only for OnAttach
            // to move them straight back onto the new body
            DestroyPhysicsBody();
            _bodyType = type;
            OnAttach();
        }
        else
        {
            _bodyType = type;
        }
    }

    void Rigidbody::OnEditorFieldsChanged(const std::span<const std::string> changed)
    {
        if (!_initialized)
        {
            return; // OnAttach reads the members
        }
        const auto has = [changed](const std::string_view name) { return std::ranges::find(changed, name) != changed.end(); };
        // The body is of the type it was made with: another one is made, as SetBodyType does
        if (has(NAMEOF(_bodyType)) && _bodyType != _attachedType)
        {
            DestroyPhysicsBody();
            OnAttach();
            return;
        }
        if (has(NAMEOF(_mass)))
        {
            SetMass(_mass);
        }
        if (has(NAMEOF(_gravityEnabled)))
        {
            SetGravityEnabled(_gravityEnabled);
        }
    }

    void Rigidbody::SetMass(float mass)
    {
        if (mass <= 0.0f)
        {
            Logger::Warn("Mass must be positive, clamping to 0.001f");
            mass = 0.001f;
        }

        _mass = mass;

        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
            return;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->SetMass(_handle, mass);
        }
    }

    float Rigidbody::GetMass() const
    {
        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
            return _mass;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            return backend->GetMass(_handle);
        }

        return _mass;
    }

    void Rigidbody::SetGravityEnabled(bool enabled)
    {
        _gravityEnabled = enabled;

        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
            return;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->SetGravityEnabled(_handle, enabled);
        }
    }

    void Rigidbody::AddForce(const Math::Vector3 &force) const
    {
        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
        {
            if (_bodyType == BodyType::Static)
            {
                Logger::Warn("Cannot add force to static Rigidbody");
            }
            return;
        }

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->AddForce(_handle, force);
        }
    }

    void Rigidbody::AddImpulse(const Math::Vector3 &impulse) const
    {
        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
        {
            if (_bodyType == BodyType::Static)
            {
                Logger::Warn("Cannot add impulse to static Rigidbody");
            }
            return;
        }

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->AddImpulse(_handle, impulse);
        }
    }

    void Rigidbody::SetVelocity(const Math::Vector3 &velocity) const
    {
        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
        {
            if (_bodyType == BodyType::Static)
            {
                Logger::Warn("Cannot set velocity on static Rigidbody");
            }
            else if (!_initialized)
            {
                _pendingVelocity = velocity;
            }
            return;
        }

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->SetVelocity(_handle, velocity);
        }
    }

    void Rigidbody::SetAngularVelocity(const Math::Vector3 &velocity) const
    {
        if (!_handle.IsValid() || _bodyType != BodyType::Dynamic)
        {
            if (_bodyType == BodyType::Static)
            {
                Logger::Warn("Cannot set angular velocity on static Rigidbody");
            }
            else if (!_initialized)
            {
                _pendingAngularVelocity = velocity;
            }
            return;
        }

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            backend->SetAngularVelocity(_handle, velocity);
        }
    }

    Math::Vector3 Rigidbody::GetVelocity() const
    {
        if (_bodyType != BodyType::Dynamic)
            return Math::Vector3::Zero;
        if (!_handle.IsValid())
            return _pendingVelocity;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            return backend->GetVelocity(_handle);
        }

        return Math::Vector3::Zero;
    }

    Math::Vector3 Rigidbody::GetAngularVelocity() const
    {
        if (_bodyType != BodyType::Dynamic)
            return Math::Vector3::Zero;
        if (!_handle.IsValid())
            return _pendingAngularVelocity;

        if (auto *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            return backend->GetAngularVelocity(_handle);
        }

        return Math::Vector3::Zero;
    }

    void Rigidbody::OnTransformChanged() const
    {
        if (!_initialized)
            return;

        // Only sync Transform → Physics for KINEMATIC bodies
        // Static bodies: shouldn't move (but we'll allow it with a warning)
        // Dynamic bodies: physics controls them, not transforms

        if (_bodyType == BodyType::Dynamic)
        {
            // Dynamic bodies are controlled BY physics, not by transform
            // Ignore manual transform changes
            return;
        }

        auto positionable = GetGameObject().GetPositionable();

        const Transform &globalTransform = positionable->GetGlobalTransform();

        auto *backend = Application::GetInstance().Get3DPhysicsBackend();
        if (!backend)
            return;

        if (_bodyType == BodyType::Kinematic)
        {
            // KINEMATIC: Smooth script-controlled movement
            backend->SetBodyTransform(
                _handle,
                globalTransform.GetPosition(),
                globalTransform.GetRotation());
        }
        else if (_bodyType == BodyType::Static)
        {
            // STATIC: Allow but warn (expensive!)
            backend->SetStaticBodyTransform(
                _handle,
                globalTransform.GetPosition(),
                globalTransform.GetRotation());

#ifdef N2ENGINE_DEBUG
            Logger::Warn("Moving a Static Rigidbody! Consider using Kinematic type instead.");
#endif
        }
    }
}

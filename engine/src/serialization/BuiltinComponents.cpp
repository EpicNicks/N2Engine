#include <memory>
#include <string>

#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/navigation/NavAgent.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/animation/SkinnedMesh.hpp"
#include "engine/audio/AudioListener.hpp"
#include "engine/audio/AudioSource.hpp"
#include "engine/example/renderers/CubeRenderer.hpp"
#include "engine/example/renderers/QuadRenderer.hpp"
#include "engine/example/renderers/SphereRenderer.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/LagCompensatedHitbox.hpp"
#include "engine/network/NetworkTransform.hpp"
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/CapsuleCollider.hpp"
#include "engine/physics/CharacterController.hpp"
#include "engine/physics/Joint.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/SpriteAnimation.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Joint2D.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/physics2d/SoftBody2D.hpp"
#include "engine/physics/SoftBody.hpp"
#include "engine/physics/SphereCollider.hpp"
#include "engine/ecs/EntityObject.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/rendering/LineRenderer.hpp"
#include "engine/rendering/MeshRenderer2D.hpp"
#include "engine/rendering/TrailRenderer.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/ParticleSystem.hpp"
#include "engine/rendering/PostProcessStack.hpp"
#include "engine/rendering/TextRenderer.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/ui/Button.hpp"
#include "engine/ui/Canvas.hpp"
#include "engine/ui/CanvasScaler.hpp"
#include "engine/ui/Image.hpp"
#include "engine/ui/LayoutGroup.hpp"
#include "engine/ui/Navigation.hpp"
#include "engine/ui/RectMask.hpp"
#include "engine/ui/RectTransform.hpp"
#include "engine/ui/ScrollView.hpp"
#include "engine/ui/Slider.hpp"
#include "engine/ui/UIText.hpp"

namespace N2Engine
{
    namespace
    {
        template <typename T>
        void Add(ComponentRegistry &registry, const std::string &typeName)
        {
            registry.Register(typeName, [](GameObject &gameObject) -> std::unique_ptr<Component>
            {
                auto component = std::make_unique<T>(gameObject);
                Component::NoteType(*component);
                return component;
            }, T::IsSingleton);
        }
    }

    // Every engine component a scene can contain. The registry's constructor calls this, so anything that
    // creates components by name links this file, and every type here with it. (A REGISTER_COMPONENT
    // static in a .cpp nothing referenced was dropped from the static engine library by the linker, and
    // in a header it only registered where the header was included.)
    // The names are what each type's GetTypeName returns, which is what scenes save.
    void RegisterBuiltinComponents(ComponentRegistry &registry)
    {
        Add<Physics::Rigidbody>(registry, "Rigidbody");
        Add<Physics::BoxCollider>(registry, "BoxCollider");
        Add<Physics::SphereCollider>(registry, "SphereCollider");
        Add<Physics::CapsuleCollider>(registry, "CapsuleCollider");
        Add<Physics::CharacterController>(registry, "CharacterController");
        Add<Physics::Joint>(registry, "Joint");
        // Registered with or without Box2D (N2ENGINE_USE_BOX2D), so a stripped build keeps scene data and the same registry
        Add<Physics2D::Rigidbody2D>(registry, "Rigidbody2D");
        Add<Physics2D::BoxCollider2D>(registry, "BoxCollider2D");
        Add<Physics2D::CircleCollider2D>(registry, "CircleCollider2D");
        Add<Physics2D::PolygonCollider2D>(registry, "PolygonCollider2D");
        Add<Physics2D::Joint2D>(registry, "Joint2D");
        Add<Physics2D::SoftBody2D>(registry, "SoftBody2D");
        Add<Rendering::Light>(registry, "Light");
        Add<Audio::AudioSource>(registry, "AudioSource");
        Add<Audio::AudioListener>(registry, "AudioListener");
        Add<Example::CubeRenderer>(registry, "CubeRenderer");
        Add<Example::SphereRenderer>(registry, "SphereRenderer");
        Add<Example::QuadRenderer>(registry, "QuadRenderer");
        Add<Rendering::Sprite2D>(registry, "Sprite2D");
        Add<Rendering::SpriteAnimation>(registry, "SpriteAnimation");
        Add<Rendering::MeshRenderer>(registry, "MeshRenderer");
        Add<Rendering::TextRenderer>(registry, "TextRenderer");
        Add<Rendering::ParticleSystem>(registry, "ParticleSystem");
        Add<Rendering::Crowd>(registry, "Crowd");
        Add<Animation::Animator>(registry, "Animator");
        Add<Animation::SkinnedMesh>(registry, "SkinnedMesh");
        Add<AI::NavMeshSurface>(registry, "NavMeshSurface");
        Add<AI::NavAgent>(registry, "NavAgent");
        Add<ECS::EntityObject>(registry, "EntityObject");
        Add<Rendering::PostProcessStack>(registry, "PostProcessStack");
        Add<Rendering::LineRenderer>(registry, "LineRenderer");
        Add<Rendering::TrailRenderer>(registry, "TrailRenderer");
        Add<Rendering::MeshRenderer2D>(registry, "MeshRenderer2D");
        Add<Physics::SoftBody>(registry, "SoftBody");
        Add<Scripting::LuaComponent>(registry, "LuaComponent");
        Add<UI::Canvas>(registry, "Canvas");
        Add<UI::CanvasScaler>(registry, "CanvasScaler");
        Add<UI::RectTransform>(registry, "RectTransform");
        Add<UI::Image>(registry, "Image");
        Add<UI::UIText>(registry, "UIText");
        Add<UI::Button>(registry, "Button");
        Add<UI::RectMask>(registry, "RectMask");
        Add<UI::ScrollView>(registry, "ScrollView");
        Add<UI::Slider>(registry, "Slider");
        Add<UI::HorizontalLayoutGroup>(registry, "HorizontalLayoutGroup");
        Add<UI::VerticalLayoutGroup>(registry, "VerticalLayoutGroup");
        Add<UI::GridLayoutGroup>(registry, "GridLayoutGroup");
        Add<UI::LayoutElement>(registry, "LayoutElement");
        Add<UI::ContentSizeFitter>(registry, "ContentSizeFitter");
        Add<UI::Navigation>(registry, "Navigation");
        Add<Network::NetworkObject>(registry, "NetworkObject");
        Add<Network::LagCompensatedHitbox>(registry, "LagCompensatedHitbox");
        Add<Network::NetworkTransform>(registry, "NetworkTransform");
    }
}

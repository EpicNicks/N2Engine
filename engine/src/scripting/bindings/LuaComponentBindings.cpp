#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/audio/AudioListener.hpp"
#include "engine/audio/AudioSource.hpp"
#include "engine/example/renderers/CubeRenderer.hpp"
#include "engine/example/renderers/QuadRenderer.hpp"
#include "engine/example/renderers/SphereRenderer.hpp"
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/CapsuleCollider.hpp"
#include "engine/physics/CharacterController.hpp"
#include "engine/physics/Joint.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics/SoftBody.hpp"
#include "engine/physics/SphereCollider.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Joint2D.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/physics2d/SoftBody2D.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/rendering/LineRenderer.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/MeshRenderer2D.hpp"
#include "engine/rendering/ParticleSystem.hpp"
#include "engine/rendering/PostProcessStack.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/SpriteAnimation.hpp"
#include "engine/rendering/TextRenderer.hpp"
#include "engine/rendering/TrailRenderer.hpp"
#include "engine/navigation/NavAgent.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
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

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        // Components reach Lua only as ComponentRef<T> handles, never as raw pointers a script could keep
        struct ComponentAccess
        {
            std::function<sol::object(GameObject &, sol::this_state)> add;
            std::function<sol::object(const GameObject &, sol::this_state)> get;
            std::function<sol::object(const GameObject &, sol::this_state)> getAll; // a plain array, maybe empty
            std::function<sol::object(Component &, lua_State *)> asLua; // null object if not this type
            std::function<std::optional<ComponentRefBase>(const sol::object &)> asRef; // nullopt if not this type
        };

        template <typename T>
        ComponentAccess MakeAccess()
        {
            return {
                [](GameObject &go, sol::this_state state)
                {
                    return sol::make_object(state, ComponentRef<T>(*go.AddComponent<T>()));
                },
                [](const GameObject &go, sol::this_state state) -> sol::object
                {
                    if (T *component = go.GetComponent<T>())
                    {
                        return sol::make_object(state, ComponentRef<T>(*component));
                    }
                    return sol::lua_nil;
                },
                [](const GameObject &go, sol::this_state state) -> sol::object
                {
                    const std::vector<T *> components = go.GetComponents<T>();
                    sol::table list = sol::state_view(state).create_table(static_cast<int>(components.size()), 0);
                    int index = 1;
                    for (T *component : components)
                    {
                        list[index++] = ComponentRef<T>(*component);
                    }
                    return list;
                },
                [](Component &component, lua_State *state) -> sol::object
                {
                    if (auto *typed = dynamic_cast<T *>(&component))
                    {
                        return sol::make_object(state, ComponentRef<T>(*typed));
                    }
                    return sol::lua_nil;
                },
                [](const sol::object &object) -> std::optional<ComponentRefBase>
                {
                    if (object.is<ComponentRef<T>>())
                    {
                        return ComponentRefBase(object.as<ComponentRef<T>>());
                    }
                    return std::nullopt;
                },
            };
        }

        // Every type here needs a Lua usertype (see BindPhysics, BindAudio, BindComponents, BindGeometry2D, BindEntities, BindNavigation, BindTweens and BindUI)
        const std::map<std::string, ComponentAccess> &ComponentTable()
        {
            static const std::map<std::string, ComponentAccess> table{
                {"Rigidbody", MakeAccess<Physics::Rigidbody>()},
                {"BoxCollider", MakeAccess<Physics::BoxCollider>()},
                {"SphereCollider", MakeAccess<Physics::SphereCollider>()},
                {"CapsuleCollider", MakeAccess<Physics::CapsuleCollider>()},
                {"CharacterController", MakeAccess<Physics::CharacterController>()},
                {"Joint", MakeAccess<Physics::Joint>()},
                {"Rigidbody2D", MakeAccess<Physics2D::Rigidbody2D>()},
                {"BoxCollider2D", MakeAccess<Physics2D::BoxCollider2D>()},
                {"CircleCollider2D", MakeAccess<Physics2D::CircleCollider2D>()},
                {"PolygonCollider2D", MakeAccess<Physics2D::PolygonCollider2D>()},
                {"Joint2D", MakeAccess<Physics2D::Joint2D>()},
                {"SoftBody2D", MakeAccess<Physics2D::SoftBody2D>()},
                {"CubeRenderer", MakeAccess<Example::CubeRenderer>()},
                {"SphereRenderer", MakeAccess<Example::SphereRenderer>()},
                {"QuadRenderer", MakeAccess<Example::QuadRenderer>()},
                {"Sprite2D", MakeAccess<Rendering::Sprite2D>()},
                {"SpriteAnimation", MakeAccess<Rendering::SpriteAnimation>()},
                {"MeshRenderer", MakeAccess<Rendering::MeshRenderer>()},
                {"TextRenderer", MakeAccess<Rendering::TextRenderer>()},
                {"ParticleSystem", MakeAccess<Rendering::ParticleSystem>()},
                {"PostProcessStack", MakeAccess<Rendering::PostProcessStack>()},
                {"LineRenderer", MakeAccess<Rendering::LineRenderer>()},
                {"TrailRenderer", MakeAccess<Rendering::TrailRenderer>()},
                {"Crowd", MakeAccess<Rendering::Crowd>()},
                {"NavMeshSurface", MakeAccess<AI::NavMeshSurface>()},
                {"NavAgent", MakeAccess<AI::NavAgent>()},
                {"Animator", MakeAccess<Animation::Animator>()},
                {"MeshRenderer2D", MakeAccess<Rendering::MeshRenderer2D>()},
                {"SoftBody", MakeAccess<Physics::SoftBody>()},
                {"Light", MakeAccess<Rendering::Light>()},
                {"AudioSource", MakeAccess<Audio::AudioSource>()},
                {"AudioListener", MakeAccess<Audio::AudioListener>()},
                {"LuaComponent", MakeAccess<LuaComponent>()},
                {"RectTransform", MakeAccess<UI::RectTransform>()},
                {"Canvas", MakeAccess<UI::Canvas>()},
                {"CanvasScaler", MakeAccess<UI::CanvasScaler>()},
                {"Image", MakeAccess<UI::Image>()},
                {"UIText", MakeAccess<UI::UIText>()},
                {"Button", MakeAccess<UI::Button>()},
                {"RectMask", MakeAccess<UI::RectMask>()},
                {"ScrollView", MakeAccess<UI::ScrollView>()},
                {"Slider", MakeAccess<UI::Slider>()},
                {"HorizontalLayoutGroup", MakeAccess<UI::HorizontalLayoutGroup>()},
                {"VerticalLayoutGroup", MakeAccess<UI::VerticalLayoutGroup>()},
                {"GridLayoutGroup", MakeAccess<UI::GridLayoutGroup>()},
                {"LayoutElement", MakeAccess<UI::LayoutElement>()},
                {"ContentSizeFitter", MakeAccess<UI::ContentSizeFitter>()},
                {"Navigation", MakeAccess<UI::Navigation>()},
            };
            return table;
        }

        const ComponentAccess &FindAccess(const std::string &typeName)
        {
            const auto &table = ComponentTable();
            if (const auto it = table.find(typeName); it != table.end())
            {
                return it->second;
            }

            std::string known;
            for (const auto &name : table | std::views::keys)
            {
                known += known.empty() ? name : ", " + name;
            }
            // sol turns this into a Lua error at the call site
            throw std::runtime_error(std::format("Unknown component type '{}'. Known types: {}", typeName, known));
        }
    }

    sol::object AddComponentByName(GameObject &gameObject, const std::string &typeName, sol::this_state state)
    {
        if (Plugins::IsPluginComponentTypeName(typeName))
        {
            const auto added = ComponentRegistry::Instance().AddTo(gameObject, typeName);
            if (!added)
            {
                throw std::runtime_error(std::format("AddComponent: {}{}", added.error(),
                                                     ComponentRegistry::Instance().IsRegistered(typeName)
                                                         ? ""
                                                         : " (is its native plugin loaded?)"));
            }
            return PluginComponentToLua(**added, state);
        }
        return FindAccess(typeName).add(gameObject, state);
    }

    sol::object GetComponentByName(const GameObject &gameObject, const std::string &typeName, sol::this_state state)
    {
        // A plugin's component (docs/scripting-lua.html#native-fields): nil when the object has none, and when its
        // plugin is not loaded
        if (Plugins::IsPluginComponentTypeName(typeName))
        {
            return GetPluginComponent(gameObject, typeName, state);
        }
        return FindAccess(typeName).get(gameObject, state);
    }

    sol::object GetComponentsByName(const GameObject &gameObject, const std::string &typeName, sol::this_state state)
    {
        if (Plugins::IsPluginComponentTypeName(typeName))
        {
            return GetPluginComponents(gameObject, typeName, state);
        }
        return FindAccess(typeName).getAll(gameObject, state);
    }

    sol::object ComponentToLua(Component &component, lua_State *state)
    {
        if (sol::object plugin = PluginComponentToLua(component, state); plugin.valid() && plugin != sol::lua_nil)
        {
            return plugin;
        }
        for (const auto &access : ComponentTable() | std::views::values)
        {
            if (sol::object typed = access.asLua(component, state); typed.valid())
            {
                return typed;
            }
        }
        return sol::make_object(state, ComponentRef<Component>(component));
    }

    bool SameComponent(const sol::object &a, const sol::object &b)
    {
        const auto asRef = [](const sol::object &object) -> std::optional<ComponentRefBase>
        {
            for (const auto &access : ComponentTable() | std::views::values)
            {
                if (auto ref = access.asRef(object))
                {
                    return ref;
                }
            }
            if (auto plugin = PluginComponentRefOf(object))
            {
                return plugin;
            }
            if (object.is<ComponentRef<Component>>())
            {
                return ComponentRefBase(object.as<ComponentRef<Component>>());
            }
            return std::nullopt;
        };

        const auto refA = asRef(a);
        const auto refB = asRef(b);
        return refA && refB && refA->RefersTo(*refB);
    }

    std::vector<std::string> GetScriptableComponentNames()
    {
        std::vector<std::string> names;
        for (const auto &name : ComponentTable() | std::views::keys)
        {
            names.push_back(name);
        }
        return names;
    }

    void BindComponents(LuaRuntime &runtime)
    {
        // Returned by ComponentToLua for components with no Lua type of their own
        BindComponentType<Component>(runtime.GetState(), "Component");

        BindRendererComponents(runtime);
        BindEffectComponents(runtime);
        BindScriptComponents(runtime);
        BindMaterialAndModel(runtime);
        BindPluginComponents(runtime);
    }
}

#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>
#include "engine/base/Asset.hpp"
#include "engine/physics/PhysicsTypes.hpp"
#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine
{
    class GameObject;
    class IRenderable;
    class Scene;
    class ReferenceResolver;

    namespace ECS
    {
        class EntityObject;
    }

    namespace Physics2D
    {
        struct Collision2D;
        struct Trigger2D;
        class Joint2D;
    }

    namespace Network
    {
        struct RpcDescriptor;
        struct RpcContext;
    }

    /// The per-frame callbacks a component type overrides, as bits: Scene skips a component in the passes it has none for
    using FrameCallbacks = std::uint8_t;
    inline constexpr FrameCallbacks kUpdateCallback = 1;
    inline constexpr FrameCallbacks kFixedUpdateCallback = 2;
    inline constexpr FrameCallbacks kLateUpdateCallback = 4;
    /// OnApplicationQuit, OnApplicationFocus and OnSafeAreaChanged: never left out, so every attached component has at least one bit
    inline constexpr FrameCallbacks kQuitCallback = 8;
    inline constexpr FrameCallbacks kAllFrameCallbacks =
        kUpdateCallback | kFixedUpdateCallback | kLateUpdateCallback | kQuitCallback;

    /**
     * Base class for all components
     * Components are attached to GameObjects and provide functionality
     */
    class Component : public Base::Asset
    {
        friend class GameObject;
        friend class Scene;

    protected:
        GameObject &_gameObject;
        bool _isMarkedForDestruction = false;
        bool _isActive = true;
        // Nested prefabs: this component's id in the prefab of the link it came from (see GameObject::GetPrefabSource)
        std::optional<Math::UUID> _prefabSource;

        explicit Component(GameObject &gameObject);

        /// Runs after SetActive changed this component's own flag. The flag fires no OnEnable/OnDisable
        /// (unlike the GameObject's), so a component that must react to it (e.g. physics) overrides this.
        virtual void OnActiveFlagChanged() {}

    private:
        // Only this component owns it, so it expires when the component is freed. Script handles keep a
        // weak_ptr to it and report the component as destroyed instead of dangling.
        std::shared_ptr<const bool> _lifetime = std::make_shared<bool>(true);

        /// The one teardown sequence for every destroy path (Destroy, RemoveComponent, scene switch):
        /// OnDisable if the component was enabled in an active hierarchy, then OnDestroy, exactly once.
        void RunDestroyCallbacks(bool objectWasActiveInHierarchy);
        // While OnDisable/OnDestroy run (before _isMarkedForDestruction is set): re-entry is a no-op, and
        // removing the component then is left to the teardown already under way
        bool _isRunningDestroyCallbacks = false;

        // Scene's bookkeeping, so it finds a component in its lists without searching them. An object is in one scene at a
        // time, and leaving it (Scene::DetachComponent) clears both.
        static constexpr std::size_t kNoSlot = std::numeric_limits<std::size_t>::max();
        std::size_t _sceneSlot = kNoSlot;  // the index in Scene::_components
        std::size_t _attachSlot = kNoSlot; // the index in Scene::_attachQueue
        // All of them unless the type is known where the component is made (NoteType): a type nobody noted is called for
        // every callback, as the virtual call decides
        FrameCallbacks _frameCallbacks = kAllFrameCallbacks;

    public:
        /// The per-frame callbacks T overrides, from the types of its member pointers. One that cannot be told (an
        /// override that is private in T, or an ambiguous base) counts as overridden.
        template <typename T>
        [[nodiscard]] static constexpr FrameCallbacks FrameCallbacksOf()
        {
            FrameCallbacks callbacks = kAllFrameCallbacks;
            if constexpr (requires { { &T::OnUpdate } -> std::same_as<void (Component::*)()>; })
            {
                callbacks &= static_cast<FrameCallbacks>(~kUpdateCallback);
            }
            if constexpr (requires { { &T::OnFixedUpdate } -> std::same_as<void (Component::*)()>; })
            {
                callbacks &= static_cast<FrameCallbacks>(~kFixedUpdateCallback);
            }
            if constexpr (requires { { &T::OnLateUpdate } -> std::same_as<void (Component::*)()>; })
            {
                callbacks &= static_cast<FrameCallbacks>(~kLateUpdateCallback);
            }
            return callbacks;
        }

        /// Tells the scene which per-frame callbacks `component` has. T must be its exact type, not a base of it: whoever
        /// made it with make_unique<T> knows. Optional, and only before it attaches: without it every callback is called.
        template <typename T>
        static void NoteType(T &component)
        {
            static_cast<Component &>(component)._frameCallbacks = FrameCallbacksOf<T>();
        }

        // Not copyable: a copy would share _lifetime, so it would expire with the original
        Component(const Component &) = delete;
        Component &operator=(const Component &) = delete;

        [[nodiscard]] GameObject& GetGameObject() const;

        /// Nested prefabs: the component's id in the prefab of the link it came from (its object's own link when the
        /// object is a link root, else the object's GetPrefabLink), or none for a component an instance added.
        /// Serialized as the component entry's "prefabSource", next to "type" and "data".
        [[nodiscard]] const std::optional<Math::UUID>& GetPrefabSource() const { return _prefabSource; }
        void SetPrefabSource(std::optional<Math::UUID> source) { _prefabSource = source; }

        // Serialization interface
        [[nodiscard]] nlohmann::json Serialize() const override;
        void Deserialize(const nlohmann::json &j) override;
        virtual void Deserialize(const nlohmann::json &j, ReferenceResolver *resolver);
        [[nodiscard]] virtual std::string GetTypeName() const = 0;

        static constexpr std::string_view ResourceTypeName = "Component";
        std::string GetResourceType() const override { return std::string(ResourceTypeName); }

        // Editor reflection (see docs/serialization.html, "Reflection"): what an inspector shows and sets

        /// The component's editable fields, which is what it saves besides the base keys (uuid, isActive). A
        /// SerializableComponent lists the members it registered; the default is none.
        [[nodiscard]] virtual std::vector<FieldInfo> DescribeFields() const { return {}; }

        /// Sets the fields `values` has keys for, and only those (a field missing from it keeps its value, even one
        /// whose deserialiser would clear it), clamping a field with a range. Throws nlohmann::json::exception for a
        /// value of the wrong type: the editor server checks a copy first, so a request is all or nothing. References
        /// are resolved through `resolver` (the caller runs its ResolveAll). The default sets nothing.
        virtual void SetEditorFields(const nlohmann::json & /*values*/, ReferenceResolver * /*resolver*/) {}

        /// One field by its name, without describing them all: for a caller that reads or sets a field often (a native
        /// plugin, docs/scripting-lua.html#native-engine-components). Null when there is none, or when the component cannot
        /// say without DescribeFields (the default, and a LuaComponent's script fields). Valid as long as the component.
        [[nodiscard]] virtual const FieldInfo *FindFieldInfo(std::string_view /*name*/) const { return nullptr; }
        /// Writes that field alone into `into`, as Serialize would. False when FindFieldInfo knows none of that name.
        virtual bool SerializeField(std::string_view /*name*/, nlohmann::json & /*into*/) const { return false; }

        /// Whether `key` is an optional state member of this component (SerializableComponent::RegisterOptionalState, such as a
        /// Sprite2D's shaderState): saved only when set, in no field schema, but settable by the editor (protocol 1.35.0)
        [[nodiscard]] virtual bool HasOptionalState(std::string_view /*key*/) const { return false; }

        /// The editor changed these fields (the keys of the JSON, a container's own key for one inside it), after
        /// SetEditorFields: a component with state derived from them rebuilds it here. Edit-mode components are
        /// never attached, so most have none.
        virtual void OnEditorFieldsChanged(std::span<const std::string> /*changed*/) {}

        // Network replication (netcode stage B2, see docs/netcode.html): what the replication layer reads and writes

        /// The component's JSON as Serialize() writes it, with the CURRENT value of every field in `replicated` (the
        /// fields DescribeFields marked replicated). The default is Serialize(): a SerializableComponent's members are its
        /// live values. A component whose live state is not what Serialize() writes (a LuaComponent keeps its script's
        /// fields in the Lua instance) overrides it. Read on the server, once per send.
        [[nodiscard]] virtual nlohmann::json SerializeReplicated(std::span<const FieldInfo> /*replicated*/) { return Serialize(); }

        /// Sets the replicated fields `values` has keys for (shaped as SetEditorFields takes them, a container's fields
        /// inside its key), on a client, from what the server sent: only the fields the server replicates are ever in
        /// it. The default is SetEditorFields followed by OnEditorFieldsChanged with the keys. May throw
        /// nlohmann::json::exception or std::invalid_argument for a value the component refuses: the caller catches.
        virtual void ApplyReplicated(const nlohmann::json &values, ReferenceResolver *resolver)
        {
            SetEditorFields(values, resolver);
            if (values.is_object())
            {
                std::vector<std::string> changed;
                for (const auto &entry : values.items())
                {
                    changed.push_back(entry.key());
                }
                OnEditorFieldsChanged(changed);
            }
        }

        // Network RPCs (netcode stage B7, see docs/netcode.html)

        /// The RPCs this component declares, sorted by name; nullptr when it has none. The default is the C++ registry's
        /// list for GetTypeName() (RegisterRpc). A LuaComponent returns the `Rpcs` table of its script.
        [[nodiscard]] virtual const std::vector<Network::RpcDescriptor> *GetRpcTable();

        /// Runs the handler of `rpc` (an entry of GetRpcTable()) with arguments already decoded and validated. False when
        /// the handler could not take them. The default calls the descriptor's C++ handler (false when it has none).
        virtual bool InvokeRpc(const Network::RpcDescriptor &rpc, const Network::RpcContext &context,
                               const std::vector<nlohmann::json> &args);

        /// `removed` is being removed from its object (in a scene opened for editing: the editor can undo it, so
        /// nothing may keep a raw pointer to it). A component that holds a pointer to another component drops it
        /// when it is `removed`. A SerializableComponent does so for its RegisterComponentRef members.
        virtual void ForgetComponent(const Component * /*removed*/) {}

        /// `removed` is being destroyed (in a scene opened for editing: the editor can undo it, so nothing may keep a
        /// raw pointer to it). A component that holds a pointer to a GameObject drops it when it is `removed`. A
        /// SerializableComponent does so for its RegisterGameObjectRef and RegisterGameObjectRefVector members.
        virtual void ForgetGameObject(const GameObject * /*removed*/) {}

        /// ForgetComponent / ForgetGameObject for many at once: drops every reference `isRemoved` says yes to, in one
        /// pass over the members (the editor destroys a subtree, and asks once per holder, not once per object)
        virtual void ForgetComponentsIf(const std::function<bool(const Component *)> & /*isRemoved*/) {}
        virtual void ForgetGameObjectsIf(const std::function<bool(const GameObject *)> & /*isRemoved*/) {}

        /// This component as a renderable, or nullptr: what a dynamic_cast answers, without its cost (Scene::Render asks
        /// every component of every active object, every frame)
        [[nodiscard]] virtual IRenderable *AsRenderable() { return nullptr; }
        /// This component as an EntityObject, or nullptr, likewise (asked once, when it joins a scene)
        [[nodiscard]] virtual const ECS::EntityObject *AsEntityObject() const { return nullptr; }

        // Lifecycle methods
        virtual void OnAttach() {}

        virtual void OnUpdate() {}

        virtual void OnFixedUpdate() {}

        virtual void OnLateUpdate() {}

        virtual void OnDestroy() {}

        virtual void OnEnable() {}

        virtual void OnDisable() {}

        virtual void OnApplicationQuit() {}

        /// The player's input went elsewhere (another window, a phone's home screen) or came back; Application::IsFocused says
        /// which it is at any time. Before the frame's OnUpdate, or at once when the platform stops the frames.
        virtual void OnApplicationFocus(bool focused) { (void)focused; }

        /// The part of the window the system draws over changed (docs/platform.html#safe-area), in pixels from each edge;
        /// Application::GetSafeAreaInsets says what it is at any time. Before the frame's OnUpdate.
        virtual void OnSafeAreaChanged(int left, int top, int right, int bottom)
        {
            (void)left;
            (void)top;
            (void)right;
            (void)bottom;
        }

        // physics collision events
        virtual void OnCollisionEnter(const Physics::Collision &collision) {}

        virtual void OnCollisionStay(const Physics::Collision &collision) {}

        virtual void OnCollisionExit(const Physics::Collision &collision) {}

        virtual void OnTriggerEnter(Physics::Trigger trigger) {}

        virtual void OnTriggerStay(Physics::Trigger trigger) {}

        virtual void OnTriggerExit(Physics::Trigger trigger) {}

        // 2D physics events (docs/physics2d.html): the same order and rules as the six above, from the 2D world
        virtual void OnCollisionEnter2D(const Physics2D::Collision2D &collision) {}

        virtual void OnCollisionStay2D(const Physics2D::Collision2D &collision) {}

        virtual void OnCollisionExit2D(const Physics2D::Collision2D &collision) {}

        virtual void OnTriggerEnter2D(const Physics2D::Trigger2D &trigger) {}

        virtual void OnTriggerStay2D(const Physics2D::Trigger2D &trigger) {}

        virtual void OnTriggerExit2D(const Physics2D::Trigger2D &trigger) {}

        /// A Joint2D on this object broke (its reaction went past its break force or torque): sent after the 2D step to every
        /// component of the object, before the joint component disables itself (docs/physics2d.html#joints)
        virtual void OnJointBreak2D(Physics2D::Joint2D &joint) {}

        /// A clip that an Animator on this object plays passed one of its events (Animator::AddEvent): sent after the Animators of
        /// the scene have moved their objects and before LateUpdate (docs/animation.html#events)
        virtual void OnAnimationEvent(const std::string &event) {}

        // Pointer events (Unity's OnMouse* messages), sent by Input::PointerDispatcher before Update to every
        // component of the object under the pointer (left button only); see docs/input.html#picking
        /// The pointer moved onto this object
        virtual void OnMouseEnter() {}

        /// Every frame the pointer is over this object (also the frame it entered)
        virtual void OnMouseOver() {}

        /// The pointer moved off this object
        virtual void OnMouseExit() {}

        /// The left button was pressed over this object
        virtual void OnMouseDown() {}

        /// Every frame the left button stays held after a Down on this object, wherever the pointer is
        virtual void OnMouseDrag() {}

        /// The left button was released after a Down on this object, wherever the pointer is
        virtual void OnMouseUp() {}

        /// The left button was released over this object after a Down on it (a click); comes before OnMouseUp
        virtual void OnMouseUpAsButton() {}

        // UI selection (issue #445): sent by UI::UINavigator to every component of the selected object; see
        // docs/ui.html#navigation
        /// This object became the selected one
        virtual void OnSelect() {}

        /// It stopped being the selected one
        virtual void OnDeselect() {}

        /// Enter, Space or the gamepad's South button was pressed while it was selected
        virtual void OnSubmit() {}

        /// Escape or the gamepad's East button was pressed while it was selected
        virtual void OnCancel() {}

        [[nodiscard]] bool IsDestroyed() const;
        /// Expires when this component is freed (for references that must not dangle, e.g. from Lua)
        [[nodiscard]] std::weak_ptr<const bool> GetLifetimeToken() const { return _lifetime; }
        [[nodiscard]] bool IsActive() const;
        /// The component's own flag alone: enabled and not marked for destruction, whether or not its object is
        /// active in the hierarchy (IsActive adds that)
        [[nodiscard]] bool IsActiveSelf() const { return _isActive && !_isMarkedForDestruction; }
        void SetActive(bool active);

        static constexpr bool IsSingleton = false;
    };
}

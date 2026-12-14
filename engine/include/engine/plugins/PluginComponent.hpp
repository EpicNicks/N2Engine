#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/Component.hpp"
#include "engine/plugins/PluginComponentType.hpp"

namespace N2Engine::Plugins
{
    struct Plugin;

    /**
     * A component of a native plugin (issue #480; docs/scripting-lua.html#native-components): the one C++ type behind
     * every "<plugin>.<component>" type name.
     *
     * With the plugin loaded, the engine keeps the values of the fields the plugin declared, saves them as keys of the
     * component's JSON, lists them for the inspector and for replication, and passes them to the plugin's callbacks. A
     * saved key that is no field, and a saved value its field cannot take, are kept and saved again (the latter until the
     * value changes; the plugin sees the default meanwhile).
     *
     * Missing (the plugin was not loaded, or has no such component, when the data was read): every saved key is kept and
     * saved as it was, the fields are described read-only with kinds read from the values, and nothing runs. Loading the
     * plugin afterwards changes nothing until the data is read again.
     */
    class PluginComponent final : public Component
    {
    public:
        /// A new component of a loaded type, with the fields' defaults. `type` has to outlive it.
        PluginComponent(GameObject &gameObject, const PluginComponentType &type);

        /// A missing one: it only keeps the data it is given
        PluginComponent(GameObject &gameObject, std::string typeName);

        /// True when no loaded plugin offers the type
        [[nodiscard]] bool IsMissing() const { return _type == nullptr; }

        /// The type, or null when missing
        [[nodiscard]] const PluginComponentType *GetType() const { return _type; }

        /// The value of the type's field `index` as the engine keeps it (during the component's own callback, the
        /// value it had when the callback began). Not for a missing component.
        [[nodiscard]] const PluginValue &GetValue(const std::size_t index) const { return _values[index]; }

        /// The index of the type's field named `name`, or nullopt (always for a missing component)
        [[nodiscard]] std::optional<std::size_t> FindField(std::string_view name) const;

        /// True while one of the plugin's callbacks runs for this component: its fields are then the callback's, and
        /// written back when it returns, so nothing else may set them meanwhile
        [[nodiscard]] bool IsInCallback() const { return _inCallback; }

        /// What create_instance made; null before OnAttach, after OnDestroy, or when it made none
        [[nodiscard]] void *GetInstance() const { return _instance; }

        /// Whether the instance's own state is in rollback snapshots and the state hash: the type has instance state
        /// callbacks and the instance exists (docs/netcode.html#component-state)
        [[nodiscard]] bool HasInstanceState() const
        {
            return _type != nullptr && _type->HasInstanceState() && _instance != nullptr;
        }

        /**
         * Puts the instance back to its state right after on_attach (saved then): what a pooled object a rollback hands
         * out again, or an instance a snapshot made before it existed, must hold to match a fresh one on another peer.
         * An error when there is no instance, or that save or this load failed.
         */
        [[nodiscard]] std::expected<void, std::string> ResetInstanceState();

        [[nodiscard]] std::string GetTypeName() const override { return _typeName; }

        [[nodiscard]] nlohmann::json Serialize() const override;
        void Deserialize(const nlohmann::json &j) override;
        void Deserialize(const nlohmann::json &j, ReferenceResolver *resolver) override;

        [[nodiscard]] std::vector<FieldInfo> DescribeFields() const override;

        /// All or nothing: throws std::invalid_argument for a value its field cannot take. A missing component sets
        /// nothing.
        void SetEditorFields(const nlohmann::json &values, ReferenceResolver *resolver) override;

        /// Serialize() with the live value of every field, never a kept saved value: what replication sends and a
        /// rollback snapshot captures is what the plugin sees
        [[nodiscard]] nlohmann::json SerializeReplicated(std::span<const FieldInfo> replicated) override;

        /// Field by field: every value its field can take is set (a kept saved value stays while the value is the one
        /// the plugin already has), and std::invalid_argument naming the others is thrown afterwards, so the caller
        /// counts the refusal while the rest of the component is still restored
        void ApplyReplicated(const nlohmann::json &values, ReferenceResolver *resolver) override;

        void OnAttach() override;
        void OnEnable() override;
        void OnUpdate() override;
        void OnFixedUpdate() override;
        void OnLateUpdate() override;
        void OnDisable() override;
        void OnDestroy() override;

        // Events (docs/scripting-lua.html#native-events): the plugin's callbacks with the contact, when it has them
        void OnCollisionEnter(const Physics::Collision &collision) override;
        void OnCollisionStay(const Physics::Collision &collision) override;
        void OnCollisionExit(const Physics::Collision &collision) override;
        void OnTriggerEnter(Physics::Trigger trigger) override;
        void OnTriggerStay(Physics::Trigger trigger) override;
        void OnTriggerExit(Physics::Trigger trigger) override;
        void OnCollisionEnter2D(const Physics2D::Collision2D &collision) override;
        void OnCollisionStay2D(const Physics2D::Collision2D &collision) override;
        void OnCollisionExit2D(const Physics2D::Collision2D &collision) override;
        void OnTriggerEnter2D(const Physics2D::Trigger2D &trigger) override;
        void OnTriggerStay2D(const Physics2D::Trigger2D &trigger) override;
        void OnTriggerExit2D(const Physics2D::Trigger2D &trigger) override;
        void OnMouseEnter() override;
        void OnMouseExit() override;
        void OnMouseDown() override;
        void OnMouseUp() override;
        void OnMouseUpAsButton() override;

    private:
        /// NotStarted until OnAttach made the instance; Over once destroyed, or when it could not be made
        enum class State : std::uint8_t { NotStarted, Running, Over };

        /// Takes a saved value into field `index`, or keeps it beside the default when the field cannot take it
        void Read(std::size_t index, const nlohmann::json &saved);

        /// Runs one of the plugin's callbacks over the field values, while the instance exists
        void Call(n2_component_function function, const char *what, double deltaTime);

        /// The same for a physics callback, with its contact
        void CallContact(n2_contact_function function, const char *what, const n2_contact &contact);

        /// What Call and CallContact share: `invoke(instance, call, error, capacity)` runs the callback
        template <typename Invoke>
        void Run(const char *what, double deltaTime, const Invoke &invoke);

        /// Logs the component's first failure
        void ReportFailure(const char *what, const std::string &why);

        const PluginComponentType *_type = nullptr;
        std::string _typeName;
        /// One per field of the type, in its order
        std::vector<PluginValue> _values;
        /// The saved value of a field that could not take it
        std::vector<std::optional<nlohmann::json>> _kept;
        /// The saved keys that are no field (all of them when missing), the base keys left out
        nlohmann::json _extra = nlohmann::json::object();

        void *_instance = nullptr;
        bool _inCallback = false;
        /// The object's handle in the world table (PluginWorld), made at the first callback
        n2_object _self = 0;
        State _state = State::NotStarted;
        bool _reportedFailure = false;
        /// What a callback is given, kept between calls so that one allocates nothing
        std::vector<n2_field_value> _callValues;
        std::vector<std::vector<char>> _callText;
        /// With instance state callbacks: the instance's state right after on_attach (ResetInstanceState)
        std::vector<std::byte> _initialState;
        /// Why that save failed (empty: it worked, or there is nothing to save)
        std::string _initialStateError;
    };

    /// Registers the plugin's component types in the ComponentRegistry (the PluginRegistry, as a plugin loads)
    void RegisterPluginComponents(const Plugin &plugin);

    /// A missing component for a type name of a plugin component's form (IsPluginComponentTypeName), warned about once
    /// per type; null for any other name
    [[nodiscard]] std::unique_ptr<Component> MakeMissingPluginComponent(const std::string &typeName,
                                                                        GameObject &gameObject);
}

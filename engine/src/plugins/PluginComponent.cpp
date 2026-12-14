#include "engine/plugins/PluginComponent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <initializer_list>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

#include "engine/GameObject.hpp"
#include "engine/Logger.hpp"
#include "engine/Time.hpp"
#include "engine/network/ReplicationCodec.hpp"
#include "engine/physics2d/Physics2DTypes.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/JsonLimits.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using json = nlohmann::json;

        /// The most fields described for a missing component (all of its data is kept, however much there is)
        constexpr std::size_t kMaxMissingFields = 256;

        /// True the first time `key` is asked about: what a warning said once uses. Bounded: past 256 distinct keys
        /// nothing more is remembered or said.
        bool FirstTime(const std::string &key)
        {
            static std::mutex mutex;
            static std::set<std::string> seen;
            const std::lock_guard lock(mutex);
            return seen.size() < 256 && seen.insert(key).second;
        }

        bool IsBaseKey(const std::string &key)
        {
            return key == "uuid" || key == "isActive";
        }

        /// Whether `value` is an object of numbers with exactly these keys
        bool IsNumbers(const json &value, const std::initializer_list<const char *> keys)
        {
            if (!value.is_object() || value.size() != keys.size())
            {
                return false;
            }
            for (const char *key : keys)
            {
                const auto found = value.find(key);
                if (found == value.end() || !found->is_number())
                {
                    return false;
                }
            }
            return true;
        }

        /// An object's replicated fields share one layout (at most kMaxReplicatedFieldsPerObject fields and
        /// kMaxReplicatedEntryBytes at their longest, or the object replicates nothing), and a plugin may declare as
        /// many replicated fields as that on its own: said when the type takes more than half of either
        void WarnOfAFullLayout(const PluginComponentType &type)
        {
            std::size_t count = 0;
            std::size_t bytes = 0;
            for (const PluginField &field : type.fields)
            {
                if (field.info.replicated)
                {
                    ++count;
                    bytes += Network::MaxEncodedBytes(field.info);
                }
            }
            bytes += (count + 7) / 8;
            if (count * 2 <= Network::kMaxReplicatedFieldsPerObject && bytes * 2 <= Network::kMaxReplicatedEntryBytes)
            {
                return;
            }
            Logger::Warn(std::format(
                "Component type '{}' replicates {} field(s) of up to {} bytes together. An object replicates at most {} "
                "fields of at most {} bytes in all, and nothing past that: {}",
                type.typeName, count, bytes, Network::kMaxReplicatedFieldsPerObject, Network::kMaxReplicatedEntryBytes,
                bytes > Network::kMaxReplicatedEntryBytes
                    ? "an object with this component replicates nothing"
                    : "an object with this component has little room for other replicated fields"));
        }

        /// What a missing component's saved value looks like
        void InferKind(const json &value, FieldInfo &info)
        {
            const auto set = [&info](const FieldKind kind, const char *typeName)
            {
                info.kind = kind;
                info.typeName = typeName;
            };
            if (value.is_boolean())
            {
                set(FieldKind::Bool, "bool");
            }
            else if (value.is_number_integer())
            {
                set(FieldKind::Int, "int64");
            }
            else if (value.is_number_float())
            {
                set(FieldKind::Float, "double");
            }
            else if (value.is_string())
            {
                set(FieldKind::String, "string");
            }
            else if (IsNumbers(value, {"x", "y"}))
            {
                set(FieldKind::Vector2, "Vector2");
            }
            else if (IsNumbers(value, {"x", "y", "z"}))
            {
                set(FieldKind::Vector3, "Vector3");
            }
            // A vector of four and a quaternion look the same
            else if (IsNumbers(value, {"w", "x", "y", "z"}))
            {
                set(FieldKind::Vector4, "Vector4");
            }
            else if (IsNumbers(value, {"r", "g", "b", "a"}))
            {
                set(FieldKind::Color, "Color");
            }
            else
            {
                set(FieldKind::Json, "json");
            }
        }
    }

    PluginComponent::PluginComponent(GameObject &gameObject, const PluginComponentType &type)
        : Component(gameObject), _type(&type), _typeName(type.typeName), _kept(type.fields.size())
    {
        _values.reserve(type.fields.size());
        for (const PluginField &field : type.fields)
        {
            _values.push_back(field.defaultValue);
        }
    }

    PluginComponent::PluginComponent(GameObject &gameObject, std::string typeName)
        : Component(gameObject), _typeName(std::move(typeName))
    {
    }

    nlohmann::json PluginComponent::Serialize() const
    {
        json j = Component::Serialize();
        // Copied without recursion: kept data can nest as deep as a scene may
        for (const auto &[key, value] : _extra.items())
        {
            j[key] = JsonLimits::IterativeCopy(value);
        }
        if (_type != nullptr)
        {
            for (std::size_t i = 0; i < _type->fields.size(); ++i)
            {
                const PluginField &field = _type->fields[i];
                if (_kept[i].has_value())
                {
                    j[field.info.name] = JsonLimits::IterativeCopy(*_kept[i]);
                }
                else
                {
                    j[field.info.name] = PluginValueToJson(field, _values[i]);
                }
            }
        }
        return j;
    }

    void PluginComponent::Deserialize(const nlohmann::json &j)
    {
        Deserialize(j, nullptr);
    }

    void PluginComponent::Deserialize(const nlohmann::json &j, ReferenceResolver *)
    {
        Component::Deserialize(j);
        if (!j.is_object())
        {
            return;
        }
        _extra = json::object();
        for (const auto &[key, value] : j.items())
        {
            if (IsBaseKey(key))
            {
                continue;
            }
            bool isField = false;
            if (_type != nullptr)
            {
                for (std::size_t i = 0; i < _type->fields.size() && !isField; ++i)
                {
                    if (_type->fields[i].info.name == key)
                    {
                        Read(i, value);
                        isField = true;
                    }
                }
            }
            if (!isField)
            {
                _extra[key] = JsonLimits::IterativeCopy(value);
            }
        }
    }

    void PluginComponent::Read(const std::size_t index, const nlohmann::json &saved)
    {
        const PluginField &field = _type->fields[index];
        if (auto value = PluginValueFromJson(field, saved))
        {
            _values[index] = std::move(*value);
            _kept[index].reset();
            return;
        }
        _values[index] = field.defaultValue;
        _kept[index] = JsonLimits::IterativeCopy(saved);
        if (FirstTime(_typeName + "/" + field.info.name))
        {
            Logger::Warn(std::format("Component '{}' on '{}': the saved value of '{}' is not a {} the field can hold. "
                                     "The plugin sees the default, and the saved value is kept.",
                                     _typeName, _gameObject.GetName(), field.info.name,
                                     FieldKindName(field.info.kind)));
        }
    }

    std::vector<FieldInfo> PluginComponent::DescribeFields() const
    {
        std::vector<FieldInfo> fields;
        if (_type != nullptr)
        {
            fields.reserve(_type->fields.size());
            for (const PluginField &field : _type->fields)
            {
                fields.push_back(field.info);
            }
            return fields;
        }
        const std::string tooltip =
            std::format("The native plugin '{}' does not offer '{}' here: read-only, saved as it is",
                        PluginNameOfComponentType(_typeName), _typeName);
        for (const auto &[key, value] : _extra.items())
        {
            if (fields.size() >= kMaxMissingFields)
            {
                break;
            }
            if (key.empty() || key == "resourcePath")
            {
                continue;
            }
            FieldInfo info;
            info.name = key;
            info.displayName = DefaultDisplayName(key);
            info.readOnly = true;
            info.tooltip = tooltip;
            InferKind(value, info);
            fields.push_back(std::move(info));
        }
        return fields;
    }

    void PluginComponent::SetEditorFields(const nlohmann::json &values, ReferenceResolver *)
    {
        if (_type == nullptr || !values.is_object())
        {
            return;
        }
        std::vector<std::pair<std::size_t, PluginValue>> taken;
        for (std::size_t i = 0; i < _type->fields.size(); ++i)
        {
            const PluginField &field = _type->fields[i];
            const auto found = values.find(field.info.name);
            if (found == values.end())
            {
                continue;
            }
            auto value = PluginValueFromJson(field, ClampFieldValue(field.info, *found));
            if (!value)
            {
                throw std::invalid_argument(std::format("Field '{}': not a {} the field can hold{}", field.info.name,
                                                        FieldKindName(field.info.kind),
                                                        field.kind == N2_FIELD_STRING
                                                            ? std::format(" (at most {} bytes)", field.textCapacity)
                                                            : std::string()));
            }
            taken.emplace_back(i, std::move(*value));
        }
        for (auto &[index, value] : taken)
        {
            _values[index] = std::move(value);
            _kept[index].reset();
        }
    }

    nlohmann::json PluginComponent::SerializeReplicated(std::span<const FieldInfo>)
    {
        json j = Serialize();
        if (_type != nullptr)
        {
            for (std::size_t i = 0; i < _type->fields.size(); ++i)
            {
                const PluginField &field = _type->fields[i];
                // A kept saved value is the field's saved form, not its value: the plugin sees (and a peer or a
                // rollback restore must get) the live one
                if (_kept[i].has_value())
                {
                    j[field.info.name] = PluginValueToJson(field, _values[i]);
                }
                // A FLOAT holds a double, but the wire carries a float: the codec refuses a larger value, so the
                // field is not sent while it holds one
                if (field.kind == N2_FIELD_FLOAT && field.info.replicated &&
                    std::fabs(_values[i].number[0]) > static_cast<double>(std::numeric_limits<float>::max()) &&
                    FirstTime(_typeName + "/" + field.info.name + "/float"))
                {
                    Logger::Warn(std::format("Component '{}' on '{}': the replicated field '{}' holds {}, beyond a "
                                             "float's range: replication does not send it while it does (said once)",
                                             _typeName, _gameObject.GetName(), field.info.name,
                                             _values[i].number[0]));
                }
            }
        }
        return j;
    }

    void PluginComponent::ApplyReplicated(const nlohmann::json &values, ReferenceResolver *)
    {
        if (_type == nullptr || !values.is_object())
        {
            return;
        }
        std::string refused;
        for (std::size_t i = 0; i < _type->fields.size(); ++i)
        {
            const PluginField &field = _type->fields[i];
            const auto found = values.find(field.info.name);
            if (found == values.end())
            {
                continue;
            }
            auto value = PluginValueFromJson(field, ClampFieldValue(field.info, *found));
            if (!value)
            {
                refused += (refused.empty() ? "'" : ", '") + field.info.name + "'";
                continue;
            }
            // Unchanged keeps what was saved for a field that could not take it, as a callback does
            if (*value != _values[i])
            {
                _values[i] = std::move(*value);
                _kept[i].reset();
            }
        }
        if (!refused.empty())
        {
            throw std::invalid_argument(
                std::format("Component '{}': refused the replicated value of {}", _typeName, refused));
        }
    }

    void PluginComponent::OnAttach()
    {
        if (_type == nullptr || _state != State::NotStarted)
        {
            return;
        }
        const n2_component &functions = _type->functions;
        if (functions.create_instance != nullptr)
        {
            try
            {
                _instance = functions.create_instance(functions.user);
            }
            catch (...)
            {
                // Against the interface's rules; the instance stays null
                _instance = nullptr;
            }
            if (_instance == nullptr)
            {
                _state = State::Over;
                ReportFailure("create_instance", "it made no instance: the component gets no callback");
                return;
            }
        }
        _state = State::Running;
        Call(functions.on_attach, "on_attach", 0.0);
        // The state a fresh instance has after on_attach, for ResetInstanceState
        _initialState.clear();
        _initialStateError.clear();
        if (_type->HasInstanceState() && _instance != nullptr)
        {
            if (auto saved = SaveInstanceState(*_type, _instance, _initialState); !saved.has_value())
            {
                _initialStateError = std::move(saved.error());
                ReportFailure("save_instance", _initialStateError);
            }
        }
    }

    std::expected<void, std::string> PluginComponent::ResetInstanceState()
    {
        if (!HasInstanceState())
        {
            return std::unexpected(std::format("Component '{}': no instance state to reset", _typeName));
        }
        if (!_initialStateError.empty())
        {
            return std::unexpected(_initialStateError);
        }
        return LoadInstanceState(*_type, _instance, _initialState);
    }

    void PluginComponent::OnEnable()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_enable, "on_enable", 0.0);
        }
    }

    void PluginComponent::OnUpdate()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_update, "on_update", static_cast<double>(Time::GetDeltaTime()));
        }
    }

    void PluginComponent::OnFixedUpdate()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_fixed_update, "on_fixed_update", static_cast<double>(Time::GetFixedDeltaTime()));
        }
    }

    void PluginComponent::OnLateUpdate()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_late_update, "on_late_update", static_cast<double>(Time::GetDeltaTime()));
        }
    }

    void PluginComponent::OnDisable()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_disable, "on_disable", 0.0);
        }
    }

    void PluginComponent::OnDestroy()
    {
        if (_type == nullptr || _state != State::Running)
        {
            _state = State::Over;
            return;
        }
        const n2_component &functions = _type->functions;
        Call(functions.on_destroy, "on_destroy", 0.0);
        _state = State::Over;
        // Not from a destructor: at the process's end the plugin's own statics may be gone
        if (_instance != nullptr && functions.free_instance != nullptr)
        {
            try
            {
                functions.free_instance(_instance, functions.user);
            }
            catch (...)
            {
                ReportFailure("free_instance", "it threw");
            }
        }
        _instance = nullptr;
    }

    namespace
    {
        void Put(double (&to)[3], const Math::Vector3 &value)
        {
            to[0] = value.x;
            to[1] = value.y;
            to[2] = value.z;
        }

        void Put(double (&to)[3], const Math::Vector2 &value)
        {
            to[0] = value.x;
            to[1] = value.y;
            to[2] = 0.0;
        }

        /// The other object and nothing else: a trigger's contact
        n2_contact ContactWith(const GameObject *other)
        {
            n2_contact contact{};
            contact.struct_size = static_cast<std::uint32_t>(sizeof(n2_contact));
            contact.other = other != nullptr ? HandleOf(*other) : 0;
            return contact;
        }

        template <typename CollisionType>
        n2_contact ContactOf(const CollisionType &collision)
        {
            n2_contact contact = ContactWith(collision.otherGameObject);
            contact.point_count =
                static_cast<std::uint32_t>(std::min<std::size_t>(collision.contacts.size(), UINT32_MAX));
            if (const auto *first = collision.GetContact())
            {
                Put(contact.point, first->point);
                Put(contact.normal, first->normal);
            }
            Put(contact.relative_velocity, collision.relativeVelocity);
            return contact;
        }
    }

    void PluginComponent::OnCollisionEnter(const Physics::Collision &collision)
    {
        if (_type != nullptr && _type->functions.on_collision_enter != nullptr)
        {
            CallContact(_type->functions.on_collision_enter, "on_collision_enter", ContactOf(collision));
        }
    }

    void PluginComponent::OnCollisionStay(const Physics::Collision &collision)
    {
        if (_type != nullptr && _type->functions.on_collision_stay != nullptr)
        {
            CallContact(_type->functions.on_collision_stay, "on_collision_stay", ContactOf(collision));
        }
    }

    void PluginComponent::OnCollisionExit(const Physics::Collision &collision)
    {
        if (_type != nullptr && _type->functions.on_collision_exit != nullptr)
        {
            CallContact(_type->functions.on_collision_exit, "on_collision_exit", ContactOf(collision));
        }
    }

    void PluginComponent::OnTriggerEnter(const Physics::Trigger trigger)
    {
        if (_type != nullptr && _type->functions.on_trigger_enter != nullptr)
        {
            CallContact(_type->functions.on_trigger_enter, "on_trigger_enter", ContactWith(trigger.otherGameObject));
        }
    }

    void PluginComponent::OnTriggerStay(const Physics::Trigger trigger)
    {
        if (_type != nullptr && _type->functions.on_trigger_stay != nullptr)
        {
            CallContact(_type->functions.on_trigger_stay, "on_trigger_stay", ContactWith(trigger.otherGameObject));
        }
    }

    void PluginComponent::OnTriggerExit(const Physics::Trigger trigger)
    {
        if (_type != nullptr && _type->functions.on_trigger_exit != nullptr)
        {
            CallContact(_type->functions.on_trigger_exit, "on_trigger_exit", ContactWith(trigger.otherGameObject));
        }
    }

    void PluginComponent::OnCollisionEnter2D(const Physics2D::Collision2D &collision)
    {
        if (_type != nullptr && _type->functions.on_collision_enter_2d != nullptr)
        {
            CallContact(_type->functions.on_collision_enter_2d, "on_collision_enter_2d", ContactOf(collision));
        }
    }

    void PluginComponent::OnCollisionStay2D(const Physics2D::Collision2D &collision)
    {
        if (_type != nullptr && _type->functions.on_collision_stay_2d != nullptr)
        {
            CallContact(_type->functions.on_collision_stay_2d, "on_collision_stay_2d", ContactOf(collision));
        }
    }

    void PluginComponent::OnCollisionExit2D(const Physics2D::Collision2D &collision)
    {
        if (_type != nullptr && _type->functions.on_collision_exit_2d != nullptr)
        {
            CallContact(_type->functions.on_collision_exit_2d, "on_collision_exit_2d", ContactOf(collision));
        }
    }

    void PluginComponent::OnTriggerEnter2D(const Physics2D::Trigger2D &trigger)
    {
        if (_type != nullptr && _type->functions.on_trigger_enter_2d != nullptr)
        {
            CallContact(_type->functions.on_trigger_enter_2d, "on_trigger_enter_2d",
                        ContactWith(trigger.otherGameObject));
        }
    }

    void PluginComponent::OnTriggerStay2D(const Physics2D::Trigger2D &trigger)
    {
        if (_type != nullptr && _type->functions.on_trigger_stay_2d != nullptr)
        {
            CallContact(_type->functions.on_trigger_stay_2d, "on_trigger_stay_2d",
                        ContactWith(trigger.otherGameObject));
        }
    }

    void PluginComponent::OnTriggerExit2D(const Physics2D::Trigger2D &trigger)
    {
        if (_type != nullptr && _type->functions.on_trigger_exit_2d != nullptr)
        {
            CallContact(_type->functions.on_trigger_exit_2d, "on_trigger_exit_2d",
                        ContactWith(trigger.otherGameObject));
        }
    }

    void PluginComponent::OnMouseEnter()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_mouse_enter, "on_mouse_enter", 0.0);
        }
    }

    void PluginComponent::OnMouseExit()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_mouse_exit, "on_mouse_exit", 0.0);
        }
    }

    void PluginComponent::OnMouseDown()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_mouse_down, "on_mouse_down", 0.0);
        }
    }

    void PluginComponent::OnMouseUp()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_mouse_up, "on_mouse_up", 0.0);
        }
    }

    void PluginComponent::OnMouseUpAsButton()
    {
        if (_type != nullptr)
        {
            Call(_type->functions.on_mouse_up_as_button, "on_mouse_up_as_button", 0.0);
        }
    }

    void PluginComponent::Call(const n2_component_function function, const char *what, const double deltaTime)
    {
        if (function == nullptr)
        {
            return;
        }
        Run(what, deltaTime,
            [function](void *instance, const n2_component_call *call, char *error, const std::uint32_t capacity)
            { return function(instance, call, error, capacity); });
    }

    void PluginComponent::CallContact(const n2_contact_function function, const char *what, const n2_contact &contact)
    {
        if (function == nullptr)
        {
            return;
        }
        Run(what, 0.0,
            [function, &contact](void *instance, const n2_component_call *call, char *error,
                                 const std::uint32_t capacity)
            { return function(instance, call, &contact, error, capacity); });
    }

    template <typename Invoke>
    void PluginComponent::Run(const char *what, const double deltaTime, const Invoke &invoke)
    {
        if (_state != State::Running)
        {
            return;
        }
        const std::size_t count = _type->fields.size();
        _callValues.resize(count);
        _callText.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const PluginField &field = _type->fields[i];
            const PluginValue &value = _values[i];
            n2_field_value &given = _callValues[i];
            std::memset(&given, 0, sizeof(given));
            if (field.kind == N2_FIELD_STRING)
            {
                std::vector<char> &buffer = _callText[i];
                buffer.assign(static_cast<std::size_t>(field.textCapacity) + 1, '\0');
                value.text.copy(buffer.data(), field.textCapacity);
                given.text = {buffer.data(), static_cast<std::uint32_t>(value.text.size()), field.textCapacity};
            }
            else if (field.kind == N2_FIELD_BOOL || field.kind == N2_FIELD_INT || field.kind == N2_FIELD_ENUM)
            {
                given.integer = value.integer;
            }
            else
            {
                std::memcpy(given.number, value.number.data(), sizeof(given.number));
            }
        }
        n2_component_call call{};
        call.struct_size = static_cast<std::uint32_t>(sizeof(n2_component_call));
        call.field_count = static_cast<std::uint32_t>(count);
        call.fields = _callValues.data();
        call.user = _type->functions.user;
        call.delta_time = deltaTime;
        if (_self == 0)
        {
            _self = HandleOf(_gameObject);
        }
        call.self = _self;
        call.world = &World();

        std::array<char, N2_PLUGIN_ERROR_CAPACITY> message{};
        int code = 0;
        // What the callback asked of the world through set_active waits for its end, and is applied after the values
        // are written back, also when it failed: the world's changes are made as they are asked for and are not undone
        // with the fields
        struct Flush
        {
            Flush() = default;
            Flush(const Flush &) = delete;
            Flush &operator=(const Flush &) = delete;
            // A destructor is noexcept: what an on_enable or on_disable of another component throws stops here
            ~Flush()
            {
                try
                {
                    FlushWorldChanges();
                }
                catch (const std::exception &e)
                {
                    Logger::Error(std::format("Applying a plugin's set_active failed: {}", e.what()));
                }
                catch (...)
                {
                    Logger::Error("Applying a plugin's set_active failed");
                }
            }
        } const flush;
        try
        {
            const WorldCallScope scope;
            // Cleared whichever way the call ends
            struct InCallback
            {
                bool &flag;
                explicit InCallback(bool &f) : flag(f) { flag = true; }
                InCallback(const InCallback &) = delete;
                InCallback &operator=(const InCallback &) = delete;
                ~InCallback() { flag = false; }
            } const inCallback(_inCallback);
            code = invoke(_instance, &call, message.data(), static_cast<std::uint32_t>(message.size()));
        }
        catch (const std::exception &e)
        {
            // Against the interface's rules, and not safe across every compiler; reported where it can be
            ReportFailure(what, std::format("it threw: {}", e.what()));
            return;
        }
        catch (...)
        {
            ReportFailure(what, "it threw");
            return;
        }
        if (code != 0)
        {
            message.back() = '\0';
            ReportFailure(what, message.front() != '\0' ? message.data() : "no reason given");
            return;
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            const PluginField &field = _type->fields[i];
            // A string left as it was needs no check and no copy
            if (field.kind == N2_FIELD_STRING && _callValues[i].text.length == _values[i].text.size() &&
                _values[i].text.compare(0, std::string::npos, _callText[i].data(), _values[i].text.size()) == 0)
            {
                continue;
            }
            auto value = PluginValueFromCall(field, _callValues[i], _callText[i].data());
            if (!value)
            {
                ReportFailure(what, std::format("it left no {} in '{}': the value is unchanged",
                                                FieldKindName(field.info.kind), field.info.name));
                continue;
            }
            // Unchanged keeps what was saved for a field that could not take it
            if (*value != _values[i])
            {
                _values[i] = std::move(*value);
                _kept[i].reset();
            }
        }
    }

    std::optional<std::size_t> PluginComponent::FindField(const std::string_view name) const
    {
        if (_type == nullptr)
        {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < _type->fields.size(); ++i)
        {
            if (_type->fields[i].info.name == name)
            {
                return i;
            }
        }
        return std::nullopt;
    }

    void PluginComponent::ReportFailure(const char *what, const std::string &why)
    {
        if (_reportedFailure)
        {
            return;
        }
        _reportedFailure = true;
        Logger::Error(std::format("Component '{}' on '{}': {} failed: {} (said once per component)", _typeName,
                                  _gameObject.GetName(), what, why));
    }

    void RegisterPluginComponents(const Plugin &plugin)
    {
        for (const PluginComponentType &type : plugin.components)
        {
            WarnOfAFullLayout(type);
            ComponentRegistry::Instance().Register(
                type.typeName,
                [&type](GameObject &gameObject) -> std::unique_ptr<Component>
                {
                    return std::make_unique<PluginComponent>(gameObject, type);
                },
                type.singleton);
        }
    }

    std::unique_ptr<Component> MakeMissingPluginComponent(const std::string &typeName, GameObject &gameObject)
    {
        const std::string_view plugin = PluginNameOfComponentType(typeName);
        if (plugin.empty())
        {
            return nullptr;
        }
        if (FirstTime(typeName))
        {
            const bool loaded = PluginRegistry::Instance().Find(plugin) != nullptr;
            Logger::Warn(std::format(
                "Component type '{}' on '{}': the native plugin '{}' {}. The component's data is kept and saved as it "
                "was, and it does nothing.",
                typeName, gameObject.GetName(), plugin,
                loaded ? "has no such component" : "is not loaded"));
        }
        return std::make_unique<PluginComponent>(gameObject, typeName);
    }
}

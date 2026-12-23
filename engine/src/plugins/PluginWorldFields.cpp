// The world table's components (n2plugin.h; docs/scripting-lua.html#native-fields and #native-engine-components): finding and
// adding them, and their fields. A plugin's component keeps its values as the table gives them. The engine's own, and
// scripts, are read and set through what the editor uses: FieldInfo and the JSON a scene saves for the field.

#include "PluginWorldInternal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <math/UUID.hpp>
#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/base/Asset.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/Resources.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/plugins/PluginWorld.hpp"
#include "engine/prefabs/PrefabFile.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/FieldInfo.hpp"
#include "engine/serialization/JsonLimits.hpp"
#include "engine/serialization/ReferenceResolver.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using namespace Detail;
        using nlohmann::json;

        bool IsMissingPlugin(const Component &component)
        {
            const auto *plugin = dynamic_cast<const PluginComponent *>(&component);
            return plugin != nullptr && plugin->IsMissing();
        }

        // ----- components -----

        int FindComponent(void *, const n2_object handle, const char *typeName, n2_component_handle *found)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("find_component", handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (found == nullptr || !ReadName(typeName, wanted))
            {
                return N2_BAD_VALUE;
            }
            n2_component_handle result = 0;
            for (const auto &component : object->GetAllComponents())
            {
                if (component->GetTypeName() == wanted && !IsMissingPlugin(*component))
                {
                    result = HandleOf(*component);
                    break;
                }
            }
            *found = result;
            return N2_OK;
        }

        int GetComponentAt(void *, const n2_object handle, const std::uint32_t index, n2_component_handle *found)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("get_component_at", handle, object); code != N2_OK)
            {
                return code;
            }
            const auto &components = object->GetAllComponents();
            if (found == nullptr || index >= components.size())
            {
                return N2_BAD_VALUE;
            }
            *found = IsMissingPlugin(*components[index]) ? 0 : HandleOf(*components[index]);
            return N2_OK;
        }

        int GetComponentType(void *, const n2_component_handle handle, char *buffer, const std::uint32_t capacity,
                             std::uint32_t *length)
        {
            Component *component = nullptr;
            const int code = Resolve("get_component_type", handle, component);
            return code != N2_OK ? code : CopyText(component->GetTypeName(), buffer, capacity, length);
        }

        int GetComponentObject(void *, const n2_component_handle handle, n2_object *object)
        {
            Component *component = nullptr;
            if (const int code = Resolve("get_component_object", handle, component); code != N2_OK)
            {
                return code;
            }
            if (object == nullptr)
            {
                return N2_BAD_VALUE;
            }
            *object = HandleOf(component->GetGameObject());
            return N2_OK;
        }

        int GetComponentActive(void *, const n2_component_handle handle, std::int32_t *active)
        {
            Component *component = nullptr;
            if (const int code = Resolve("get_component_active", handle, component); code != N2_OK)
            {
                return code;
            }
            if (active == nullptr)
            {
                return N2_BAD_VALUE;
            }
            // Its own flag: IsActive also asks the object's
            *active = component->IsActiveSelf() ? 1 : 0;
            return N2_OK;
        }

        int SetComponentActive(void *, const n2_component_handle handle, const std::int32_t active)
        {
            Component *component = nullptr;
            if (const int code = Resolve("set_component_active", handle, component); code != N2_OK)
            {
                return code;
            }
            // By handle: it may be gone when the callback ends
            Defer([handle, active]
                  {
                      if (Component *target = ComponentOf(handle))
                      {
                          target->SetActive(active != 0);
                      }
                  });
            return N2_OK;
        }

        int AddComponent(void *, const n2_object handle, const char *typeName, n2_component_handle *added)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("add_component", handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (added == nullptr || !ReadName(typeName, wanted))
            {
                return N2_BAD_VALUE;
            }
            if (object->IsDestroyed())
            {
                return N2_GONE;
            }
            return Guarded("add_component", [&]
            {
                const auto component = ComponentRegistry::Instance().AddTo(*object, wanted);
                if (!component)
                {
                    SayRefused("add_component", component.error());
                    return N2_REFUSED;
                }
                *added = HandleOf(**component);
                return N2_OK;
            });
        }

        // ----- a field of any component -----

        /// The field `name` or `_name`, as the component describes it
        struct Field
        {
            const FieldInfo *info = nullptr;
            bool alone = false; // SerializeField knows it
            std::vector<FieldInfo> described;
        };

        bool FindField(const Component &component, const std::string &name, Field &field)
        {
            const std::string underscored = '_' + name;
            for (const std::string *wanted : {&name, &underscored})
            {
                if (const FieldInfo *info = component.FindFieldInfo(*wanted))
                {
                    field.info = info;
                    field.alone = true;
                    return true;
                }
            }
            field.described = component.DescribeFields();
            for (const std::string *wanted : {&name, &underscored})
            {
                const auto found = std::ranges::find(field.described, *wanted, &FieldInfo::name);
                if (found != field.described.end())
                {
                    field.info = &*found;
                    return true;
                }
            }
            return false;
        }

        /// The field's value as the scene saves it
        json Read(Component &component, const Field &field)
        {
            json all = json::object();
            if (!field.alone)
            {
                // A script's fields: their live values
                all = component.SerializeReplicated(std::span(field.info, 1));
            }
            else if (!component.SerializeField(field.info->name, all))
            {
                return nullptr;
            }
            const json *holder = &all;
            if (!field.info->container.empty())
            {
                const auto container = all.find(field.info->container);
                if (container == all.end() || !container->is_object())
                {
                    return nullptr;
                }
                holder = &*container;
            }
            const auto found = holder->find(field.info->name);
            return found != holder->end() ? *found : json();
        }

        void Write(Component &component, const FieldInfo &field, const json &value, ReferenceResolver &resolver)
        {
            if (!field.container.empty())
            {
                // Into the script's instance, not only what it saves
                json values = json::object();
                values[field.container] = json::object();
                values[field.container][field.name] = ClampFieldValue(field, value);
                component.ApplyReplicated(values, &resolver);
                resolver.ResolveAll();
                return;
            }
            // `field` may live in what SetEditorFields rebuilds (a script changed by its scriptUUID)
            const std::array<std::string, 1> changed{field.name};
            json values = json::object();
            values[changed[0]] = value;
            component.SetEditorFields(values, &resolver);
            resolver.ResolveAll();
            component.OnEditorFieldsChanged(changed);
        }

        std::uint32_t KindOf(const FieldKind kind)
        {
            switch (kind)
            {
            case FieldKind::Bool:
                return N2_FIELD_BOOL;
            case FieldKind::Int:
                return N2_FIELD_INT;
            case FieldKind::Float:
                return N2_FIELD_FLOAT;
            case FieldKind::String:
                return N2_FIELD_STRING;
            case FieldKind::Vector2:
                return N2_FIELD_VECTOR2;
            case FieldKind::Vector3:
                return N2_FIELD_VECTOR3;
            case FieldKind::Vector4:
                return N2_FIELD_VECTOR4;
            case FieldKind::Quaternion:
                return N2_FIELD_QUATERNION;
            case FieldKind::Color:
                return N2_FIELD_COLOR;
            case FieldKind::Enum:
                return N2_FIELD_ENUM;
            case FieldKind::AssetRef:
            case FieldKind::PrefabRef:
                return N2_FIELD_ASSET;
            case FieldKind::GameObjectRef:
                return N2_FIELD_OBJECT;
            case FieldKind::ComponentRef:
                return N2_FIELD_COMPONENT;
            default:
                return N2_FIELD_JSON;
            }
        }

        /// The JSON keys of a kind made of numbers, in the order the table gives them; null past the last
        std::array<const char *, 4> KeysOf(const FieldInfo &field)
        {
            switch (field.kind)
            {
            case FieldKind::Vector2:
                return {"x", "y", nullptr, nullptr};
            case FieldKind::Vector3:
                return {"x", "y", "z", nullptr};
            case FieldKind::Color:
                if (field.typeName == "Vector3")
                {
                    return {"x", "y", "z", nullptr};
                }
                if (field.typeName != "Vector4")
                {
                    return {"r", "g", "b", "a"};
                }
                return {"x", "y", "z", "w"};
            default:
                return {"x", "y", "z", "w"};
            }
        }

        /// The UUID of a saved reference: a string, or {"$ref": string} inside a container; none for null and ""
        std::optional<Math::UUID> UuidOf(const json &value)
        {
            const json *text = &value;
            if (value.is_object())
            {
                const auto wrapped = value.find("$ref");
                if (wrapped == value.end())
                {
                    return std::nullopt;
                }
                text = &*wrapped;
            }
            if (!text->is_string())
            {
                return std::nullopt;
            }
            const auto uuid = Math::UUID::FromString(text->get<std::string>());
            return uuid.has_value() ? std::optional(*uuid) : std::nullopt;
        }

        json ReferenceTo(const FieldInfo &field, const std::optional<Math::UUID> &uuid)
        {
            const json reference = uuid ? json(uuid->ToString()) : json(nullptr);
            // A prefab's UUID is a plain string, also in a container (FieldKind::PrefabRef)
            if (field.container.empty() || field.kind == FieldKind::PrefabRef)
            {
                return reference;
            }
            json wrapped = json::object();
            wrapped["$ref"] = reference; // null for none
            return wrapped;
        }

        GameObject::Ptr ObjectIn(const Component &from, const Math::UUID &uuid)
        {
            Scene *const scene = from.GetGameObject().GetScene();
            return scene != nullptr ? scene->FindGameObjectByUUID(uuid) : nullptr;
        }

        Component *ComponentIn(const Component &from, const Math::UUID &uuid)
        {
            Component *result = nullptr;
            if (const Scene *scene = from.GetGameObject().GetScene())
            {
                scene->TraverseAll([&](const GameObject::Ptr &object)
                {
                    for (const auto &component : object->GetAllComponents())
                    {
                        if (component->GetUUID() == uuid)
                        {
                            result = component.get();
                        }
                    }
                });
            }
            return result;
        }

        /// The asset a UUID or a res:// path names, when the project has it and it is one the field takes
        std::optional<Math::UUID> AssetFor(const FieldInfo &field, const std::string &text)
        {
            IO::ResourceLoader &loader = IO::ResourceLoader::Instance();
            const IO::AssetMetadata *meta = nullptr;
            std::optional<Math::UUID> uuid;
            if (text.starts_with("res://"))
            {
                meta = loader.GetMetadata(IO::ResourcePath(text));
                if (meta == nullptr)
                {
                    return std::nullopt;
                }
                uuid = meta->uuid;
            }
            else
            {
                uuid = UuidOf(json(text));
                if (!uuid)
                {
                    return std::nullopt;
                }
                meta = loader.GetMetadata(*uuid);
            }
            const std::string_view wanted =
                field.kind == FieldKind::PrefabRef ? std::string_view(PrefabFile::ResourceTypeName) : field.assetType;
            if (meta != nullptr)
            {
                return wanted.empty() || meta->resourceType == wanted ? uuid : std::nullopt;
            }
            // Not a file of the project: a part of a model, an asset made at run time, a built-in mesh
            const bool known = field.kind != FieldKind::PrefabRef &&
                               (loader.FindSubAssetLocation(*uuid) != nullptr ||
                                IO::Resources::Instance().GetAsset<Base::Asset>(*uuid) != nullptr ||
                                Rendering::Mesh::FindBuiltin(*uuid) != nullptr);
            return known ? uuid : std::nullopt;
        }

        int GiveText(const std::string &text, n2_field_value &value)
        {
            if (value.text.capacity > 0 && value.text.data == nullptr)
            {
                return N2_BAD_VALUE;
            }
            const std::size_t copied = std::min<std::size_t>(text.size(), value.text.capacity);
            if (copied > 0)
            {
                std::memcpy(value.text.data, text.data(), copied);
            }
            value.text.length = static_cast<std::uint32_t>(text.size());
            return N2_OK;
        }

        int GetEngineField(Component &component, const Field &field, n2_field_value &value)
        {
            const FieldInfo &info = *field.info;
            const json current = Read(component, field);
            switch (info.kind)
            {
            case FieldKind::Bool:
                value.integer = current.is_boolean() && current.get<bool>() ? 1 : 0;
                return N2_OK;
            case FieldKind::Int:
                value.integer = current.is_number() ? current.get<std::int64_t>() : 0;
                return N2_OK;
            case FieldKind::Float:
                value.number[0] = current.is_number() ? current.get<double>() : 0.0;
                return N2_OK;
            case FieldKind::Vector2:
            case FieldKind::Vector3:
            case FieldKind::Vector4:
            case FieldKind::Quaternion:
            case FieldKind::Color:
            {
                const std::array<const char *, 4> keys = KeysOf(info);
                for (std::size_t i = 0; i < keys.size(); ++i)
                {
                    // An alpha left out is opaque
                    double number = info.kind == FieldKind::Color && i == 3 ? 1.0 : 0.0;
                    if (keys[i] != nullptr && current.is_object())
                    {
                        if (const auto found = current.find(keys[i]); found != current.end() && found->is_number())
                        {
                            number = found->get<double>();
                        }
                    }
                    value.number[i] = number;
                }
                return N2_OK;
            }
            case FieldKind::Enum:
            {
                const auto found = current.is_string()
                                       ? std::ranges::find(info.enumOptions, current.get_ref<const std::string &>())
                                       : info.enumOptions.end();
                if (found == info.enumOptions.end())
                {
                    return N2_BAD_VALUE;
                }
                value.integer = found - info.enumOptions.begin();
                return N2_OK;
            }
            case FieldKind::String:
                return GiveText(current.is_string() ? current.get<std::string>() : std::string(), value);
            case FieldKind::AssetRef:
            case FieldKind::PrefabRef:
            {
                const auto uuid = UuidOf(current);
                return GiveText(uuid ? uuid->ToString() : std::string(), value);
            }
            case FieldKind::GameObjectRef:
            {
                const auto uuid = UuidOf(current);
                const GameObject::Ptr object = uuid ? ObjectIn(component, *uuid) : nullptr;
                value.integer = object ? static_cast<std::int64_t>(HandleOf(*object)) : 0;
                return N2_OK;
            }
            case FieldKind::ComponentRef:
            {
                const auto uuid = UuidOf(current);
                Component *const target = uuid ? ComponentIn(component, *uuid) : nullptr;
                value.integer = target != nullptr ? static_cast<std::int64_t>(HandleOf(*target)) : 0;
                return N2_OK;
            }
            default:
                return GiveText(JsonLimits::IterativeDump(current), value);
            }
        }

        /// The references of a list written as JSON, made known to the resolver: false when one names nothing in the scene
        bool KnowReferences(Component &component, const FieldInfo &info, const json &list, ReferenceResolver &resolver)
        {
            if (!list.is_array())
            {
                return true; // the field's own check refuses it
            }
            for (const json &entry : list)
            {
                if (entry.is_null())
                {
                    continue;
                }
                const auto uuid = UuidOf(entry);
                if (!uuid)
                {
                    return false;
                }
                if (info.kind == FieldKind::GameObjectRefList)
                {
                    const GameObject::Ptr object = ObjectIn(component, *uuid);
                    if (!object)
                    {
                        return false;
                    }
                    resolver.RegisterGameObject(*uuid, object.get());
                }
                else
                {
                    Component *const target = ComponentIn(component, *uuid);
                    if (target == nullptr)
                    {
                        return false;
                    }
                    resolver.RegisterComponent(*uuid, target);
                }
            }
            return true;
        }

        /// The value a plugin gave, as the scene's JSON for the field, or the code that refuses it
        int TakeEngineValue(Component &component, const FieldInfo &info, const n2_field_value &value, json &taken,
                            ReferenceResolver &resolver)
        {
            const std::uint32_t kind = KindOf(info.kind);
            std::string text;
            if (kind == N2_FIELD_STRING || kind == N2_FIELD_ASSET || kind == N2_FIELD_JSON)
            {
                if (value.text.length > 0 && value.text.data == nullptr)
                {
                    return N2_BAD_VALUE;
                }
                if (value.text.length > 0)
                {
                    text.assign(value.text.data, value.text.length);
                }
            }
            switch (info.kind)
            {
            case FieldKind::Bool:
                taken = value.integer != 0;
                return N2_OK;
            case FieldKind::Int:
                taken = value.integer;
                return N2_OK;
            case FieldKind::Float:
                taken = value.number[0];
                return N2_OK;
            case FieldKind::Vector2:
            case FieldKind::Vector3:
            case FieldKind::Vector4:
            case FieldKind::Quaternion:
            case FieldKind::Color:
            {
                std::array<double, 4> numbers{value.number[0], value.number[1], value.number[2], value.number[3]};
                if (info.kind == FieldKind::Quaternion)
                {
                    Math::Quaternion rotation;
                    if (!ReadRotation(numbers.data(), rotation))
                    {
                        return N2_BAD_VALUE;
                    }
                    numbers = {rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()};
                }
                taken = json::object();
                const std::array<const char *, 4> keys = KeysOf(info);
                for (std::size_t i = 0; i < keys.size(); ++i)
                {
                    if (keys[i] == nullptr)
                    {
                        continue;
                    }
                    if (!FitsAFloat(numbers[i]))
                    {
                        return N2_BAD_VALUE;
                    }
                    taken[keys[i]] = numbers[i];
                }
                return N2_OK;
            }
            case FieldKind::Enum:
                if (value.integer < 0 || static_cast<std::uint64_t>(value.integer) >= info.enumOptions.size())
                {
                    return N2_BAD_VALUE;
                }
                taken = info.enumOptions[static_cast<std::size_t>(value.integer)];
                return N2_OK;
            case FieldKind::String:
                taken = text;
                static_cast<void>(taken.dump()); // throws for text that is not UTF-8, which no scene could save
                return N2_OK;
            case FieldKind::AssetRef:
            case FieldKind::PrefabRef:
            {
                const auto uuid = text.empty() ? std::nullopt : AssetFor(info, text);
                if (!uuid && !text.empty())
                {
                    return N2_BAD_VALUE;
                }
                taken = ReferenceTo(info, uuid);
                return N2_OK;
            }
            case FieldKind::GameObjectRef:
            {
                if (value.integer == 0)
                {
                    taken = ReferenceTo(info, std::nullopt);
                    return N2_OK;
                }
                const GameObject::Ptr object = ObjectOf(static_cast<n2_object>(value.integer));
                if (!object)
                {
                    return N2_GONE;
                }
                resolver.RegisterGameObject(object->GetUUID(), object.get());
                taken = ReferenceTo(info, object->GetUUID());
                return N2_OK;
            }
            case FieldKind::ComponentRef:
            {
                if (value.integer == 0)
                {
                    taken = ReferenceTo(info, std::nullopt);
                    return N2_OK;
                }
                Component *const target = ComponentOf(static_cast<n2_component_handle>(value.integer));
                if (target == nullptr)
                {
                    return N2_GONE;
                }
                // The field names the type it takes: another would silently become none
                if (info.typeName != "Component" && ComponentRegistry::Instance().IsRegistered(info.typeName) &&
                    target->GetTypeName() != info.typeName)
                {
                    return N2_BAD_VALUE;
                }
                resolver.RegisterComponent(target->GetUUID(), target);
                taken = ReferenceTo(info, target->GetUUID());
                return N2_OK;
            }
            default:
                if (JsonLimits::NestsDeeperThan(text, 64))
                {
                    return N2_BAD_VALUE;
                }
                taken = json::parse(text);
                if ((info.kind == FieldKind::GameObjectRefList || info.kind == FieldKind::ComponentRefList) &&
                    !KnowReferences(component, info, taken, resolver))
                {
                    return N2_BAD_VALUE;
                }
                return N2_OK;
            }
        }

        // ----- the table's field functions -----

        int GetField(void *, const n2_component_handle handle, const char *name, std::uint32_t *kind,
                     n2_field_value *value)
        {
            Component *component = nullptr;
            if (const int code = Resolve("get_field", handle, component); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (!ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            const auto *plugin = dynamic_cast<const PluginComponent *>(component);
            if (plugin == nullptr)
            {
                return Guarded("get_field", [&]
                {
                    Field field;
                    if (!FindField(*component, wanted, field))
                    {
                        return N2_NO_FIELD;
                    }
                    if (value == nullptr)
                    {
                        return N2_BAD_VALUE;
                    }
                    const int code = GetEngineField(*component, field, *value);
                    if (code == N2_OK && kind != nullptr)
                    {
                        *kind = KindOf(field.info->kind);
                    }
                    return code;
                });
            }
            const std::optional<std::size_t> index = plugin->FindField(wanted);
            if (!index)
            {
                return N2_NO_FIELD;
            }
            if (value == nullptr)
            {
                return N2_BAD_VALUE;
            }
            const PluginField &field = plugin->GetType()->fields[*index];
            const PluginValue &current = plugin->GetValue(*index);
            if (field.kind == N2_FIELD_STRING)
            {
                if (const int code = GiveText(current.text, *value); code != N2_OK)
                {
                    return code;
                }
            }
            else if (field.kind == N2_FIELD_BOOL || field.kind == N2_FIELD_INT || field.kind == N2_FIELD_ENUM)
            {
                value->integer = current.integer;
            }
            else
            {
                std::memcpy(value->number, current.number.data(), sizeof(value->number));
            }
            if (kind != nullptr)
            {
                *kind = field.kind;
            }
            return N2_OK;
        }

        int SetPluginField(PluginComponent &component, const std::string &name, const n2_field_value *value)
        {
            const std::optional<std::size_t> index = component.FindField(name);
            if (!index)
            {
                return N2_NO_FIELD;
            }
            if (component.IsInCallback())
            {
                return N2_NOT_NOW;
            }
            const PluginField &field = component.GetType()->fields[*index];
            if (value == nullptr ||
                (field.kind == N2_FIELD_STRING && value->text.length > 0 && value->text.data == nullptr))
            {
                return N2_BAD_VALUE;
            }
            // Checked as a callback's write, then set through the editor's path, which clamps to the range
            const std::optional<PluginValue> taken = PluginValueFromCall(field, *value, value->text.data);
            if (!taken)
            {
                return N2_BAD_VALUE;
            }
            const json values{{field.info.name, PluginValueToJson(field, *taken)}};
            // The editor's own check first (EditorServer's SetComponentValues): a read-only field is refused
            if (ValidateFieldValues(component.DescribeFields(), values))
            {
                return N2_BAD_VALUE;
            }
            component.SetEditorFields(values, nullptr);
            return N2_OK;
        }

        int SetField(void *, const n2_component_handle handle, const char *name, const n2_field_value *value)
        {
            Component *component = nullptr;
            if (const int code = Resolve("set_field", handle, component); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (!ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            // Nothing may be thrown into the plugin
            try
            {
                if (auto *plugin = dynamic_cast<PluginComponent *>(component))
                {
                    return SetPluginField(*plugin, wanted, value);
                }
                Field field;
                if (!FindField(*component, wanted, field))
                {
                    return N2_NO_FIELD;
                }
                if (value == nullptr || field.info->readOnly)
                {
                    return N2_BAD_VALUE;
                }
                ReferenceResolver resolver;
                json taken;
                if (const int code = TakeEngineValue(*component, *field.info, *value, taken, resolver); code != N2_OK)
                {
                    return code;
                }
                if (ValidateFieldValue(*field.info, taken))
                {
                    return N2_BAD_VALUE;
                }
                Write(*component, *field.info, taken, resolver);
                return N2_OK;
            }
            catch (...)
            {
                return N2_BAD_VALUE;
            }
        }

        int GetFieldOption(void *, const n2_component_handle handle, const char *name, const std::uint32_t index,
                           char *buffer, const std::uint32_t capacity, std::uint32_t *length)
        {
            Component *component = nullptr;
            if (const int code = Resolve("get_field_option", handle, component); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (!ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("get_field_option", [&]
            {
                Field field;
                if (!FindField(*component, wanted, field))
                {
                    return N2_NO_FIELD;
                }
                if (field.info->kind != FieldKind::Enum || index >= field.info->enumOptions.size())
                {
                    return N2_BAD_VALUE;
                }
                return CopyText(field.info->enumOptions[index], buffer, capacity, length);
            });
        }
    }

    void Detail::AddFields(n2_world &world)
    {
        world.find_component = &FindComponent;
        world.get_field = &GetField;
        world.set_field = &SetField;
        world.get_component_at = &GetComponentAt;
        world.get_component_type = &GetComponentType;
        world.get_component_object = &GetComponentObject;
        world.get_component_active = &GetComponentActive;
        world.set_component_active = &SetComponentActive;
        world.get_field_option = &GetFieldOption;
        world.add_component = &AddComponent;
    }
}

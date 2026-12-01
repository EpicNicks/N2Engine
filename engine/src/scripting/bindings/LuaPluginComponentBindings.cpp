// Scripts and native plugin components (issue #480 stage P7c; docs/scripting-lua.html#native-fields): GetComponent with
// a "<plugin>.<component>" name gives a PluginComponent reference whose fields read and write as members
// (spinner.angle, spinner.speed = 90). A write goes through the editor's path, so it is checked and clamped as an
// inspector's is.

#include <cmath>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <math/Vector4.hpp>
#include <nlohmann/json.hpp>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/GameObject.hpp"
#include "engine/common/Color.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        using Plugins::PluginComponent;
        using Plugins::PluginField;
        using Plugins::PluginValue;
        using Ref = ComponentRef<PluginComponent>;
        using json = nlohmann::json;

        /// A component of a loaded plugin's type of that name; a missing one is not offered
        bool IsOffered(const Component &component, const std::string &typeName, PluginComponent *&plugin)
        {
            plugin = dynamic_cast<PluginComponent *>(const_cast<Component *>(&component));
            return plugin != nullptr && !plugin->IsMissing() && plugin->GetTypeName() == typeName;
        }

        std::string FieldList(const PluginComponent &component)
        {
            std::string names;
            for (const PluginField &field : component.GetType()->fields)
            {
                names += (names.empty() ? "" : ", ") + field.info.name;
            }
            return names.empty() ? std::string("none") : names;
        }

        std::size_t RequireField(const PluginComponent &component, const std::string &name)
        {
            if (const auto index = component.FindField(name))
            {
                return *index;
            }
            throw std::runtime_error(std::format("{} has no field '{}'. Its fields: {}", component.GetTypeName(), name,
                                                 FieldList(component)));
        }

        sol::object ValueToLua(const PluginField &field, const PluginValue &value, lua_State *state)
        {
            const auto &n = value.number;
            switch (field.kind)
            {
            case N2_FIELD_BOOL:
                return sol::make_object(state, value.integer != 0);
            case N2_FIELD_INT:
                return sol::make_object(state, value.integer);
            case N2_FIELD_FLOAT:
                return sol::make_object(state, n[0]);
            case N2_FIELD_STRING:
                return sol::make_object(state, value.text);
            case N2_FIELD_VECTOR2:
                return sol::make_object(state, Math::Vector2(static_cast<float>(n[0]), static_cast<float>(n[1])));
            case N2_FIELD_VECTOR3:
                return sol::make_object(state, Math::Vector3(static_cast<float>(n[0]), static_cast<float>(n[1]),
                                                             static_cast<float>(n[2])));
            case N2_FIELD_VECTOR4: // the engine's Vector4 is built (w, x, y, z)
                return sol::make_object(state, Math::Vector4(static_cast<float>(n[3]), static_cast<float>(n[0]),
                                                             static_cast<float>(n[1]), static_cast<float>(n[2])));
            case N2_FIELD_QUATERNION: // and its Quaternion too
                return sol::make_object(state, Math::Quaternion(static_cast<float>(n[3]), static_cast<float>(n[0]),
                                                                static_cast<float>(n[1]), static_cast<float>(n[2])));
            case N2_FIELD_COLOR: // a Color is a Vector4 whose w, x, y, z are r, g, b, a
                return sol::make_object(state, Common::Color(static_cast<float>(n[0]), static_cast<float>(n[1]),
                                                             static_cast<float>(n[2]), static_cast<float>(n[3])));
            case N2_FIELD_ENUM:
            {
                const auto index = static_cast<std::size_t>(value.integer);
                if (index < field.info.enumOptions.size())
                {
                    return sol::make_object(state, field.info.enumOptions[index]);
                }
                return sol::lua_nil;
            }
            default:
                return sol::lua_nil;
            }
        }

        /// What `value` is for the error that names it
        std::string Described(const sol::object &value)
        {
            return std::string(sol::type_name(value.lua_state(), value.get_type()));
        }

        /// The value a script gave, in the form the saved data and the editor use; throws naming what was expected
        json LuaToJson(const PluginComponent &component, const PluginField &field, const sol::object &value)
        {
            const auto wrong = [&](const char *expected)
            {
                return std::runtime_error(std::format("{}.{} takes {}, not a {}", component.GetTypeName(),
                                                      field.info.name, expected, Described(value)));
            };
            switch (field.kind)
            {
            case N2_FIELD_BOOL:
                if (value.get_type() != sol::type::boolean)
                {
                    throw wrong("a boolean");
                }
                return value.as<bool>();
            case N2_FIELD_INT:
            {
                if (value.get_type() != sol::type::number)
                {
                    throw wrong("an integer");
                }
                value.push();
                const bool isInteger = lua_isinteger(value.lua_state(), -1) != 0;
                lua_pop(value.lua_state(), 1);
                if (isInteger)
                {
                    return value.as<std::int64_t>();
                }
                // A float with a whole value is taken, as the editor's JSON number would be
                const double number = value.as<double>();
                if (!std::isfinite(number) || number != std::floor(number) || number < -9.2233720368547758e18 ||
                    number >= 9.2233720368547758e18)
                {
                    throw wrong("an integer");
                }
                return static_cast<std::int64_t>(number);
            }
            case N2_FIELD_FLOAT:
                if (value.get_type() != sol::type::number)
                {
                    throw wrong("a number");
                }
                return value.as<double>();
            case N2_FIELD_STRING:
            case N2_FIELD_ENUM:
                if (value.get_type() != sol::type::string)
                {
                    throw wrong(field.kind == N2_FIELD_ENUM ? "an option's name" : "a string");
                }
                return value.as<std::string>();
            case N2_FIELD_VECTOR2:
                if (!value.is<Math::Vector2>())
                {
                    throw wrong("a Vector2");
                }
                {
                    const auto v = value.as<Math::Vector2>();
                    return json{{"x", v.x}, {"y", v.y}};
                }
            case N2_FIELD_VECTOR3:
                if (!value.is<Math::Vector3>())
                {
                    throw wrong("a Vector3");
                }
                {
                    const auto v = value.as<Math::Vector3>();
                    return json{{"x", v.x}, {"y", v.y}, {"z", v.z}};
                }
            case N2_FIELD_VECTOR4:
                if (!value.is<Math::Vector4>())
                {
                    throw wrong("a Vector4");
                }
                {
                    const auto v = value.as<Math::Vector4>();
                    return json{{"x", v.x}, {"y", v.y}, {"z", v.z}, {"w", v.w}};
                }
            case N2_FIELD_QUATERNION:
                if (!value.is<Math::Quaternion>())
                {
                    throw wrong("a Quaternion");
                }
                {
                    const auto q = value.as<Math::Quaternion>();
                    return json{{"x", q.GetX()}, {"y", q.GetY()}, {"z", q.GetZ()}, {"w", q.GetW()}};
                }
            case N2_FIELD_COLOR:
                if (!value.is<Common::Color>())
                {
                    throw wrong("a Color");
                }
                {
                    const Common::Color &c = value.as<const Common::Color &>();
                    return json{{"r", c.r}, {"g", c.g}, {"b", c.b}, {"a", c.a}};
                }
            default:
                throw wrong("a value it knows");
            }
        }

        sol::object ReadField(const Ref &ref, const std::string &name, lua_State *state)
        {
            const auto component = ref.Pin();
            const std::size_t index = RequireField(*component, name);
            return ValueToLua(component->GetType()->fields[index], component->GetValue(index), state);
        }

        void WriteField(const Ref &ref, const std::string &name, const sol::object &value)
        {
            const auto component = ref.Pin();
            const std::size_t index = RequireField(*component, name);
            const PluginField &field = component->GetType()->fields[index];
            const json given = LuaToJson(*component, field, value);
            // The editor's own check first (EditorServer's SetComponentValues): read-only fields and its messages
            if (const auto problem = ValidateFieldValues(component->DescribeFields(), json{{field.info.name, given}}))
            {
                throw std::runtime_error(std::format("{}: {}", component->GetTypeName(), *problem));
            }
            try
            {
                // The editor's path: clamped to a range, all or nothing
                component->SetEditorFields(json{{field.info.name, given}}, nullptr);
            }
            catch (const std::invalid_argument &e)
            {
                throw std::runtime_error(std::format("{}: {}", component->GetTypeName(), e.what()));
            }
        }

        std::string KeyName(const sol::stack_object &key)
        {
            if (key.get_type() != sol::type::string)
            {
                throw std::runtime_error(std::format("a PluginComponent's fields are named by strings, not by a {}",
                                                     Described(sol::object(key))));
            }
            return key.as<std::string>();
        }
    }

    sol::object PluginComponentToLua(Component &component, lua_State *state)
    {
        auto *plugin = dynamic_cast<PluginComponent *>(&component);
        if (plugin == nullptr || plugin->IsMissing())
        {
            return sol::lua_nil;
        }
        return sol::make_object(state, Ref(*plugin));
    }

    std::optional<ComponentRefBase> PluginComponentRefOf(const sol::object &object)
    {
        if (object.is<Ref>())
        {
            return ComponentRefBase(object.as<Ref>());
        }
        return std::nullopt;
    }

    sol::object GetPluginComponent(const GameObject &gameObject, const std::string &typeName, sol::this_state state)
    {
        for (const auto &component : gameObject.GetAllComponents())
        {
            PluginComponent *plugin = nullptr;
            if (IsOffered(*component, typeName, plugin))
            {
                return sol::make_object(state, Ref(*plugin));
            }
        }
        return sol::lua_nil;
    }

    sol::object GetPluginComponents(const GameObject &gameObject, const std::string &typeName, sol::this_state state)
    {
        sol::table list = sol::state_view(state).create_table();
        int index = 1;
        for (const auto &component : gameObject.GetAllComponents())
        {
            PluginComponent *plugin = nullptr;
            if (IsOffered(*component, typeName, plugin))
            {
                list[index++] = Ref(*plugin);
            }
        }
        return list;
    }

    void BindPluginComponents(LuaRuntime &runtime)
    {
        BindComponentType<PluginComponent>(
            runtime.GetState(), "PluginComponent",
            "GetTypeName", [](const Ref &ref) { return ref.Pin()->GetTypeName(); },
            "GetFieldNames", [](const Ref &ref)
            {
                std::vector<std::string> names;
                for (const PluginField &field : ref.Pin()->GetType()->fields)
                {
                    names.push_back(field.info.name);
                }
                return sol::as_table(std::move(names));
            },
            // Reach a field whose name a method has (a field named "IsValid")
            "GetField", [](const Ref &ref, const std::string &name, sol::this_state state)
            { return ReadField(ref, name, state); },
            "SetField", [](const Ref &ref, const std::string &name, const sol::object &value)
            { WriteField(ref, name, value); },
            // Any other key is a field
            sol::meta_function::index, [](const Ref &ref, const sol::stack_object key, sol::this_state state)
            { return ReadField(ref, KeyName(key), state); },
            sol::meta_function::new_index, [](const Ref &ref, const sol::stack_object key, const sol::object &value)
            { WriteField(ref, KeyName(key), value); });
    }
}

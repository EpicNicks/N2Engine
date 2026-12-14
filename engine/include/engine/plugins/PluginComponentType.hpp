#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <n2plugin.h>

#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Plugins
{
    /// A field's value as the engine keeps it: the member its kind uses, the others zero
    struct PluginValue
    {
        /// Bool (0 or 1), Int, Enum (the index of the option)
        std::int64_t integer = 0;
        /// Float ([0]), vectors (x, y, z, w), quaternion (x, y, z, w), colour (r, g, b, a)
        std::array<double, 4> number{};
        /// String
        std::string text;

        bool operator==(const PluginValue &) const = default;
    };

    /// One field of a component type, copied from the plugin's n2_field
    struct PluginField
    {
        /// N2_FIELD_*
        std::uint32_t kind = 0;
        /// What the inspector, the saved form and replication use: the name (the saved key), kind, options, range,
        /// replication and tooltip
        FieldInfo info;
        PluginValue defaultValue;
        /// String: the most bytes it holds
        std::uint32_t textCapacity = 0;
    };

    /// A component type a plugin registered. Unchanged once the plugin is loaded, and kept for the life of the process:
    /// its components point at it.
    struct PluginComponentType
    {
        /// As the plugin named it
        std::string name;
        /// "<plugin>.<name>": the component type's name in the engine. Set when the plugin has loaded.
        std::string typeName;
        bool singleton = false;
        std::vector<PluginField> fields;
        /// The plugin's `user` and functions. The pointers to the description (name, fields) are null.
        n2_component functions{};

        /// Whether its instances' own state is in rollback snapshots and the state hash (save_instance and load_instance
        /// set; docs/netcode.html#component-state)
        [[nodiscard]] bool HasInstanceState() const noexcept { return functions.save_instance != nullptr; }
    };

    /**
     * Copies and checks a description a plugin handed to register_component: names, kinds, flags, limits, ranges,
     * options and defaults (include/n2plugin.h). The error says what is wrong. typeName is left empty.
     */
    [[nodiscard]] std::expected<PluginComponentType, std::string> ReadPluginComponentType(const n2_component *component);

    /// Sets the type's name, "<plugin>.<component>", and each enum field's type name, "<plugin>.<component>.<field>":
    /// two dots, so no enum is ever taken for a component type (IsPluginComponentTypeName)
    void NamePluginComponentType(PluginComponentType &type, std::string_view plugin);

    /// Whether `typeName` has the form of a plugin component's, "<plugin>.<component>". No component type of the engine,
    /// and none REGISTER_COMPONENT makes, has a '.' in its name.
    [[nodiscard]] bool IsPluginComponentTypeName(std::string_view typeName);

    /// The plugin part of a plugin component's type name; empty for any other name
    [[nodiscard]] std::string_view PluginNameOfComponentType(std::string_view typeName);

    /// A value as the component's saved JSON has it: a boolean, a number, a string, {x,y[,z[,w]]}, {r,g,b,a} or an
    /// option's name
    [[nodiscard]] nlohmann::json PluginValueToJson(const PluginField &field, const PluginValue &value);

    /**
     * The value `json` holds for the field, or nullopt when it is not one: another JSON type, an object without exactly
     * the kind's keys (a colour may leave "a" out: 1), a number the field cannot hold, a quaternion of length zero, a
     * string longer than the field's capacity or not UTF-8, a name that is not an option. A range is not applied.
     */
    [[nodiscard]] std::optional<PluginValue> PluginValueFromJson(const PluginField &field, const nlohmann::json &json);

    /**
     * The value a plugin left in a callback's field, or nullopt when it is not one: a number that is not finite (or does
     * not fit a float, for a vector, quaternion or colour), a quaternion of length zero, an enum index outside the
     * options, a string length above the capacity or bytes that are not UTF-8. `text` is the host's buffer for a string
     * field (the pointer the plugin was given: the one in `value` is not read).
     */
    [[nodiscard]] std::optional<PluginValue> PluginValueFromCall(const PluginField &field, const n2_field_value &value,
                                                                 const char *text);
}

#include "engine/plugins/PluginComponentType.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <utility>

#include "engine/network/ReplicationCodec.hpp"
#include "engine/plugins/PluginRegistry.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using json = nlohmann::json;

        /// The bytes of n2_component and n2_field up to their last member of the first version: what a plugin's
        /// struct_size and field_size must cover. Members appended later are read only when covered.
        constexpr std::size_t kComponentSize = offsetof(n2_component, on_destroy) + sizeof(n2_component::on_destroy);
        constexpr std::size_t kFieldSize = offsetof(n2_field, tooltip) + sizeof(n2_field::tooltip);
        /// The largest n2_field_size accepted: the host multiplies it by the field's index
        constexpr std::size_t kMaxFieldSize = 4096;
        constexpr std::size_t kMaxOptionLength = 64;

        constexpr std::uint32_t kFieldFlags =
            N2_FIELD_RANGE | N2_FIELD_REPLICATED | N2_FIELD_READ_ONLY | N2_FIELD_HIDDEN;

        /// The keys a field may not have: every component's saved JSON has the first three, and the engine treats the
        /// other two as a script's
        constexpr const char *kReservedFieldNames[] = {"uuid", "isActive", "resourcePath", "scriptData", "scriptUUID"};

        /// A zero-terminated string of at most `longest` bytes, reading no further than one byte past that
        std::optional<std::string> BoundedText(const char *text, const std::size_t longest)
        {
            if (text == nullptr)
            {
                return std::nullopt;
            }
            std::size_t length = 0;
            while (text[length] != '\0')
            {
                if (++length > longest)
                {
                    return std::nullopt;
                }
            }
            return std::string(text, length);
        }

        bool IsIdentifier(const std::string_view name)
        {
            const auto isCharacter = [](const char c)
            {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            };
            return !name.empty() && name.size() <= PluginRegistry::MaxNameLength &&
                   std::ranges::all_of(name, isCharacter) && !(name.front() >= '0' && name.front() <= '9');
        }

        /// The replication codec's check (in every build, not only a networked one): no exception on the failure path
        bool IsUtf8(const std::string_view text)
        {
            return Network::IsValidUtf8(text);
        }

        /// How many of PluginValue::number a kind uses
        std::size_t NumberCount(const std::uint32_t kind)
        {
            switch (kind)
            {
            case N2_FIELD_FLOAT: return 1;
            case N2_FIELD_VECTOR2: return 2;
            case N2_FIELD_VECTOR3: return 3;
            case N2_FIELD_VECTOR4:
            case N2_FIELD_QUATERNION:
            case N2_FIELD_COLOR: return 4;
            default: return 0;
            }
        }

        /// The JSON keys of a vector, quaternion or colour, in the order of PluginValue::number
        const char *KeyOf(const std::uint32_t kind, const std::size_t index)
        {
            static constexpr const char *kAxes[] = {"x", "y", "z", "w"};
            static constexpr const char *kChannels[] = {"r", "g", "b", "a"};
            return kind == N2_FIELD_COLOR ? kChannels[index] : kAxes[index];
        }

        /// Whether the numbers a value holds are ones its kind can take
        bool NumbersFit(const std::uint32_t kind, const PluginValue &value)
        {
            const std::size_t count = NumberCount(kind);
            double lengthSquared = 0.0;
            for (std::size_t i = 0; i < count; ++i)
            {
                const double number = value.number[i];
                // A float field holds a double; the others are floats in the engine
                if (!std::isfinite(number) || (kind != N2_FIELD_FLOAT && std::fabs(number) >
                                                   static_cast<double>(std::numeric_limits<float>::max())))
                {
                    return false;
                }
                lengthSquared += number * number;
            }
            return kind != N2_FIELD_QUATERNION || lengthSquared > 1e-6;
        }

        std::expected<PluginField, std::string> ReadField(const n2_field &source, const std::string &component)
        {
            const auto name = BoundedText(source.name, PluginRegistry::MaxNameLength);
            if (!name || !IsIdentifier(*name))
            {
                return std::unexpected(std::format(
                    "component '{}': a field name is not letters, digits and '_' (not first a digit), at most 64",
                    component));
            }
            const auto refuse = [&](const std::string_view why)
            {
                return std::unexpected(std::format("component '{}', field '{}': {}", component, *name, why));
            };
            if (std::ranges::any_of(kReservedFieldNames, [&name](const char *reserved) { return *name == reserved; }))
            {
                return refuse("the name is reserved");
            }
            if (source.kind < N2_FIELD_BOOL || source.kind > N2_FIELD_ENUM)
            {
                return refuse("unknown kind");
            }
            if ((source.flags & ~kFieldFlags) != 0 || source.reserved != 0)
            {
                return refuse("unknown flags, or reserved is not 0");
            }

            PluginField field;
            field.kind = source.kind;
            FieldInfo &info = field.info;
            info.name = *name;
            info.displayName = DefaultDisplayName(*name);
            info.hidden = (source.flags & N2_FIELD_HIDDEN) != 0;
            info.readOnly = (source.flags & N2_FIELD_READ_ONLY) != 0;
            info.replicated = (source.flags & N2_FIELD_REPLICATED) != 0;
            if (source.tooltip != nullptr)
            {
                auto tooltip = BoundedText(source.tooltip, N2_PLUGIN_MAX_TOOLTIP);
                if (!tooltip || !IsUtf8(*tooltip))
                {
                    return refuse("the tooltip is not UTF-8 of at most 1024 bytes");
                }
                info.tooltip = std::move(*tooltip);
            }

            switch (source.kind)
            {
            case N2_FIELD_BOOL:
                info.kind = FieldKind::Bool;
                info.typeName = "bool";
                break;
            case N2_FIELD_INT:
                info.kind = FieldKind::Int;
                info.typeName = "int64";
                info.limits = {static_cast<double>(std::numeric_limits<std::int64_t>::lowest()),
                               static_cast<double>(std::numeric_limits<std::int64_t>::max())};
                break;
            case N2_FIELD_FLOAT:
                info.kind = FieldKind::Float;
                info.typeName = "double";
                info.limits = {std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max()};
                break;
            case N2_FIELD_STRING:
                info.kind = FieldKind::String;
                info.typeName = "string";
                break;
            case N2_FIELD_VECTOR2:
                info.kind = FieldKind::Vector2;
                info.typeName = "Vector2";
                break;
            case N2_FIELD_VECTOR3:
                info.kind = FieldKind::Vector3;
                info.typeName = "Vector3";
                break;
            case N2_FIELD_VECTOR4:
                info.kind = FieldKind::Vector4;
                info.typeName = "Vector4";
                break;
            case N2_FIELD_QUATERNION:
                info.kind = FieldKind::Quaternion;
                info.typeName = "Quaternion";
                break;
            case N2_FIELD_COLOR:
                info.kind = FieldKind::Color;
                info.typeName = "Color";
                break;
            default:
                info.kind = FieldKind::Enum;
                // "<plugin>.<component>.<field>" once the plugin has loaded (NamePluginComponentType)
                info.typeName = "enum";
                break;
            }

            if (source.kind == N2_FIELD_ENUM)
            {
                if (source.options == nullptr || source.option_count == 0 || source.option_count > N2_PLUGIN_MAX_OPTIONS)
                {
                    return refuse("an enum needs 1 to 256 options");
                }
                for (std::uint32_t i = 0; i < source.option_count; ++i)
                {
                    auto option = BoundedText(source.options[i], kMaxOptionLength);
                    if (!option || option->empty() || !IsUtf8(*option))
                    {
                        return refuse("an option is not UTF-8 of 1 to 64 bytes");
                    }
                    if (std::ranges::find(info.enumOptions, *option) != info.enumOptions.end())
                    {
                        return refuse("an option is listed twice");
                    }
                    info.enumOptions.push_back(std::move(*option));
                }
            }
            else if (source.options != nullptr || source.option_count != 0)
            {
                return refuse("only an enum has options");
            }

            const bool steps = source.kind == N2_FIELD_FLOAT || source.kind == N2_FIELD_VECTOR2 ||
                               source.kind == N2_FIELD_VECTOR3 || source.kind == N2_FIELD_VECTOR4;
            if (!std::isfinite(source.replication_step) || source.replication_step < 0.0 ||
                (source.replication_step > 0.0 && !steps))
            {
                return refuse("replication_step is 0, or above 0 for a float or a vector");
            }
            info.replicationStep = source.replication_step;

            // The default, read as a value a callback wrote is
            std::string text;
            n2_field_value given = source.default_value;
            if (source.kind == N2_FIELD_STRING)
            {
                const n2_text &chosen = source.default_value.text;
                field.textCapacity = chosen.capacity == 0 ? N2_PLUGIN_DEFAULT_TEXT : chosen.capacity;
                if (field.textCapacity > N2_PLUGIN_MAX_TEXT)
                {
                    return refuse("a string holds at most 4096 bytes");
                }
                if (chosen.length > field.textCapacity || (chosen.length > 0 && chosen.data == nullptr))
                {
                    return refuse("the default text is longer than the capacity, or null");
                }
                if (chosen.length > 0)
                {
                    text.assign(chosen.data, chosen.length);
                }
                given.text.capacity = field.textCapacity;
            }
            else if (source.kind == N2_FIELD_QUATERNION &&
                     std::ranges::all_of(given.number, [](const double number) { return number == 0.0; }))
            {
                given.number[3] = 1.0;
            }
            auto value = PluginValueFromCall(field, given, text.data());
            if (!value)
            {
                return refuse("the default is not a value of the kind");
            }
            field.defaultValue = std::move(*value);

            if ((source.flags & N2_FIELD_RANGE) != 0)
            {
                if (source.kind != N2_FIELD_INT && source.kind != N2_FIELD_FLOAT)
                {
                    return refuse("only an int or a float has a range");
                }
                if (!std::isfinite(source.minimum) || !std::isfinite(source.maximum) || source.minimum > source.maximum)
                {
                    return refuse("the range is not two finite numbers, the smaller first");
                }
                const double chosen = source.kind == N2_FIELD_INT ? static_cast<double>(field.defaultValue.integer)
                                                                  : field.defaultValue.number[0];
                if (chosen < source.minimum || chosen > source.maximum)
                {
                    return refuse("the default is outside the range");
                }
                info.range = {source.minimum, source.maximum};
            }
            return field;
        }
    }

    std::expected<PluginComponentType, std::string> ReadPluginComponentType(const n2_component *component)
    {
        if (component == nullptr || component->struct_size < kComponentSize)
        {
            return std::unexpected(std::string("a component description is null, or its struct_size is too small"));
        }
        PluginComponentType type;
        // Every member after the first version's is a function pointer: one the struct_size covers only in part is
        // left null, never copied as half a pointer
        std::size_t covered = std::min<std::size_t>(component->struct_size, sizeof(type.functions));
        covered = kComponentSize + (covered - kComponentSize) / sizeof(void (*)()) * sizeof(void (*)());
        std::memcpy(&type.functions, component, covered);
        const n2_component &source = type.functions;

        const auto name = BoundedText(source.name, PluginRegistry::MaxNameLength);
        if (!name || !IsIdentifier(*name))
        {
            return std::unexpected(
                std::string("a component name is not letters, digits and '_' (not first a digit), at most 64"));
        }
        type.name = *name;
        if ((source.flags & ~N2_COMPONENT_SINGLETON) != 0)
        {
            return std::unexpected(std::format("component '{}': unknown flags", type.name));
        }
        type.singleton = (source.flags & N2_COMPONENT_SINGLETON) != 0;
        if (source.field_count > N2_PLUGIN_MAX_FIELDS)
        {
            return std::unexpected(std::format("component '{}': more than {} fields", type.name, N2_PLUGIN_MAX_FIELDS));
        }
        if (source.field_count > 0 &&
            (source.fields == nullptr || source.field_size < kFieldSize || source.field_size > kMaxFieldSize ||
             source.field_size % alignof(n2_field) != 0))
        {
            return std::unexpected(
                std::format("component '{}': fields is null, or field_size is not sizeof(n2_field)", type.name));
        }
        const auto *bytes = reinterpret_cast<const unsigned char *>(source.fields);
        for (std::uint32_t i = 0; i < source.field_count; ++i)
        {
            n2_field raw{};
            std::memcpy(&raw, bytes + static_cast<std::size_t>(i) * source.field_size,
                        std::min<std::size_t>(source.field_size, sizeof(raw)));
            auto field = ReadField(raw, type.name);
            if (!field)
            {
                return std::unexpected(std::move(field.error()));
            }
            if (std::ranges::any_of(type.fields, [&field](const PluginField &other)
                { return other.info.name == field->info.name; }))
            {
                return std::unexpected(
                    std::format("component '{}': the field '{}' is declared twice", type.name, field->info.name));
            }
            type.fields.push_back(std::move(*field));
        }
        // The instance state callbacks (docs/netcode.html#component-state): a struct_size that covers them only in part
        // left the uncovered ones null above, so it is refused rather than taken for a type without some of them
        constexpr std::size_t kStateEnd = offsetof(n2_component, hash_instance) + sizeof(n2_component::hash_instance);
        if (component->struct_size > offsetof(n2_component, save_instance) && component->struct_size < kStateEnd)
        {
            return std::unexpected(std::format("component '{}': its struct_size covers the instance state callbacks "
                                               "only in part",
                                               type.name));
        }
        const bool saves = source.save_instance != nullptr;
        const bool loads = source.load_instance != nullptr;
        if (saves != loads)
        {
            return std::unexpected(std::format("component '{}': save_instance and load_instance come together", type.name));
        }
        if (source.hash_instance != nullptr && !saves)
        {
            return std::unexpected(
                std::format("component '{}': hash_instance needs save_instance and load_instance", type.name));
        }
        if (saves && source.create_instance == nullptr)
        {
            return std::unexpected(
                std::format("component '{}': the instance state callbacks need create_instance", type.name));
        }
        // Everything described has been copied: only user and the functions are kept
        type.functions.name = nullptr;
        type.functions.fields = nullptr;
        return type;
    }

    void NamePluginComponentType(PluginComponentType &type, const std::string_view plugin)
    {
        type.typeName = std::format("{}.{}", plugin, type.name);
        for (PluginField &field : type.fields)
        {
            if (field.kind == N2_FIELD_ENUM)
            {
                field.info.typeName = std::format("{}.{}", type.typeName, field.info.name);
            }
        }
    }

    bool IsPluginComponentTypeName(const std::string_view typeName)
    {
        return !PluginNameOfComponentType(typeName).empty();
    }

    std::string_view PluginNameOfComponentType(const std::string_view typeName)
    {
        const std::size_t dot = typeName.find('.');
        if (dot == std::string_view::npos || !PluginRegistry::IsPluginName(typeName.substr(0, dot)) ||
            !IsIdentifier(typeName.substr(dot + 1)))
        {
            return {};
        }
        return typeName.substr(0, dot);
    }

    nlohmann::json PluginValueToJson(const PluginField &field, const PluginValue &value)
    {
        switch (field.kind)
        {
        case N2_FIELD_BOOL:
            return value.integer != 0;
        case N2_FIELD_INT:
            return value.integer;
        case N2_FIELD_FLOAT:
            return value.number[0];
        case N2_FIELD_STRING:
            return value.text;
        case N2_FIELD_ENUM:
        {
            const auto index = static_cast<std::size_t>(value.integer);
            return index < field.info.enumOptions.size() ? json(field.info.enumOptions[index]) : json(nullptr);
        }
        default:
        {
            json object = json::object();
            for (std::size_t i = 0; i < NumberCount(field.kind); ++i)
            {
                object[KeyOf(field.kind, i)] = value.number[i];
            }
            return object;
        }
        }
    }

    std::optional<PluginValue> PluginValueFromJson(const PluginField &field, const nlohmann::json &data)
    {
        PluginValue value;
        switch (field.kind)
        {
        case N2_FIELD_BOOL:
            if (!data.is_boolean())
            {
                return std::nullopt;
            }
            value.integer = data.get<bool>() ? 1 : 0;
            return value;
        case N2_FIELD_INT:
        {
            constexpr double kTwoTo63 = 9223372036854775808.0;
            if (data.is_number_unsigned())
            {
                const auto number = data.get<std::uint64_t>();
                if (number > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                {
                    return std::nullopt;
                }
                value.integer = static_cast<std::int64_t>(number);
            }
            else if (data.is_number_integer())
            {
                value.integer = data.get<std::int64_t>();
            }
            else
            {
                // 3.0 is 3, as for the engine's own integer fields
                if (!data.is_number_float())
                {
                    return std::nullopt;
                }
                const double number = data.get<double>();
                if (!std::isfinite(number) || number != std::trunc(number) || number < -kTwoTo63 || number >= kTwoTo63)
                {
                    return std::nullopt;
                }
                value.integer = static_cast<std::int64_t>(number);
            }
            return value;
        }
        case N2_FIELD_FLOAT:
            if (!data.is_number() || !std::isfinite(data.get<double>()))
            {
                return std::nullopt;
            }
            value.number[0] = data.get<double>();
            return value;
        case N2_FIELD_STRING:
            if (!data.is_string() || data.get_ref<const std::string &>().size() > field.textCapacity ||
                !IsUtf8(data.get_ref<const std::string &>()))
            {
                return std::nullopt;
            }
            value.text = data.get<std::string>();
            return value;
        case N2_FIELD_ENUM:
        {
            if (!data.is_string())
            {
                return std::nullopt;
            }
            const auto found = std::ranges::find(field.info.enumOptions, data.get_ref<const std::string &>());
            if (found == field.info.enumOptions.end())
            {
                return std::nullopt;
            }
            value.integer = found - field.info.enumOptions.begin();
            return value;
        }
        default:
        {
            if (!data.is_object())
            {
                return std::nullopt;
            }
            std::size_t read = 0;
            for (std::size_t i = 0; i < NumberCount(field.kind); ++i)
            {
                const auto found = data.find(KeyOf(field.kind, i));
                if (found == data.end())
                {
                    if (field.kind != N2_FIELD_COLOR || i != 3)
                    {
                        return std::nullopt;
                    }
                    value.number[i] = 1.0;
                    continue;
                }
                if (!found->is_number())
                {
                    return std::nullopt;
                }
                value.number[i] = found->get<double>();
                ++read;
            }
            // A key more would be lost when the value is saved again
            if (data.size() != read || !NumbersFit(field.kind, value))
            {
                return std::nullopt;
            }
            return value;
        }
        }
    }

    std::optional<PluginValue> PluginValueFromCall(const PluginField &field, const n2_field_value &source,
                                                   const char *text)
    {
        PluginValue value;
        switch (field.kind)
        {
        case N2_FIELD_BOOL:
            value.integer = source.integer != 0 ? 1 : 0;
            return value;
        case N2_FIELD_INT:
            value.integer = source.integer;
            return value;
        case N2_FIELD_ENUM:
            if (source.integer < 0 || static_cast<std::uint64_t>(source.integer) >= field.info.enumOptions.size())
            {
                return std::nullopt;
            }
            value.integer = source.integer;
            return value;
        case N2_FIELD_STRING:
            if (source.text.length > field.textCapacity)
            {
                return std::nullopt;
            }
            if (source.text.length > 0)
            {
                value.text.assign(text, source.text.length);
            }
            if (!IsUtf8(value.text))
            {
                return std::nullopt;
            }
            return value;
        default:
            for (std::size_t i = 0; i < NumberCount(field.kind); ++i)
            {
                value.number[i] = source.number[i];
            }
            if (!NumbersFit(field.kind, value))
            {
                return std::nullopt;
            }
            return value;
        }
    }
}

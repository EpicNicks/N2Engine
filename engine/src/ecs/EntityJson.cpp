#include "engine/ecs/EntityJson.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <string_view>

#include <math/UUID.hpp>

#include "engine/io/AssetIds.hpp"

namespace N2Engine::ECS
{
    namespace
    {
        using Json = nlohmann::json;

        /// What is wrong, or "" once the field is set
        std::string SetField(const FieldKind kind, const Json &json, std::byte *field)
        {
            if (kind == FieldKind::Entity)
            {
                return "is an entity, which a file cannot name";
            }
            if (kind == FieldKind::Asset)
            {
                if (!json.is_string())
                {
                    return "takes a text, the path of an asset";
                }
                const auto &text = json.get_ref<const std::string &>();
                const std::optional<Math::UUID> uuid = IO::AssetIdFromText(text);
                if (!uuid)
                {
                    return std::format("names an asset that is not there, '{}'", text);
                }
                std::memcpy(field, uuid->GetBytes().data(), uuid->GetBytes().size());
                return "";
            }

            std::array<double, 4> numbers{};
            LoadField(kind, field, numbers);
            const std::string_view letters = FieldLetters(kind);
            if (kind == FieldKind::Bool)
            {
                if (!json.is_boolean())
                {
                    return "takes true or false";
                }
                numbers[0] = json.get<bool>() ? 1.0 : 0.0;
            }
            else if (letters.empty())
            {
                if (!json.is_number())
                {
                    return "takes a number";
                }
                numbers[0] = json.get<double>();
            }
            else if (json.is_array())
            {
                if (json.size() != letters.size() || !std::ranges::all_of(json, [](const Json &one) { return one.is_number(); }))
                {
                    return std::format("takes {} numbers", letters.size());
                }
                std::ranges::transform(json, numbers.begin(), [](const Json &one) { return one.get<double>(); });
            }
            else if (json.is_object())
            {
                for (const auto &[key, value] : json.items())
                {
                    const std::size_t at = key.size() == 1 ? letters.find(key[0]) : std::string_view::npos;
                    if (at == std::string_view::npos || !value.is_number())
                    {
                        return std::format("takes a number for each of the letters {}", letters);
                    }
                    numbers[at] = value.get<double>();
                }
            }
            else
            {
                return std::format("takes an object with the letters {}, or {} numbers", letters, letters.size());
            }
            return StoreField(kind, field, numbers) ? "" : "takes numbers that are finite";
        }

        Json FieldToJson(const FieldKind kind, const std::byte *field)
        {
            if (kind == FieldKind::Asset)
            {
                Math::UUID uuid;
                std::memcpy(static_cast<void *>(&uuid), field, sizeof(uuid));
                return IO::AssetIdToText(uuid);
            }
            std::array<double, 4> numbers{};
            LoadField(kind, field, numbers);
            // JSON has no infinity: such a number is null
            const auto number = [](const double value) { return std::isfinite(value) ? Json(value) : Json(); };
            const std::string_view letters = FieldLetters(kind);
            if (kind == FieldKind::Bool)
            {
                return numbers[0] != 0.0;
            }
            if (kind == FieldKind::Int)
            {
                return static_cast<std::int64_t>(numbers[0]);
            }
            if (letters.empty())
            {
                return number(numbers[0]);
            }
            Json json = Json::object();
            for (std::size_t i = 0; i < letters.size(); ++i)
            {
                json[std::string(1, letters[i])] = number(numbers[i]);
            }
            return json;
        }
    }

    std::vector<std::string> SetFromJson(const ComponentDesc &desc, const Json &json, const std::span<std::byte> component)
    {
        std::vector<std::string> wrong;
        if (json.is_boolean() && json.get<bool>())
        {
            return wrong;
        }
        if (const FieldDesc *const whole = WholeField(desc))
        {
            if (const std::string problem = SetField(whole->kind, json, component.data() + whole->offset); !problem.empty())
            {
                wrong.push_back(std::format("{} {}", desc.name, problem));
            }
            return wrong;
        }
        if (!json.is_object())
        {
            wrong.push_back(std::format("{} takes an object with its fields, or true", desc.name));
            return wrong;
        }
        for (const auto &[name, value] : json.items())
        {
            const auto field = std::ranges::find(desc.fields, name, &FieldDesc::name);
            if (field == desc.fields.end())
            {
                wrong.push_back(std::format("{} has no field '{}'", desc.name, name));
            }
            else if (const std::string problem = SetField(field->kind, value, component.data() + field->offset); !problem.empty())
            {
                wrong.push_back(std::format("{}.{} {}", desc.name, name, problem));
            }
        }
        return wrong;
    }

    Json ToJson(const ComponentDesc &desc, const std::span<const std::byte> component)
    {
        if (const FieldDesc *const whole = WholeField(desc))
        {
            return FieldToJson(whole->kind, component.data() + whole->offset);
        }
        Json json = Json::object();
        for (const FieldDesc &field : desc.fields)
        {
            if (field.kind != FieldKind::Entity)
            {
                json[field.name] = FieldToJson(field.kind, component.data() + field.offset);
            }
        }
        return json;
    }
}

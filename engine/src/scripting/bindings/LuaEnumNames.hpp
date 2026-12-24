#pragma once

// Enum values by their scene-file names, for the bindings. Not an engine header.

#include <algorithm>
#include <format>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Scripting::Bindings
{
    /// An enum value from its scene-file name; anything else is an error naming the options
    template <typename E>
    E ParseName(const std::string &name, const std::string_view caller)
    {
        const std::vector<std::string> options = FieldTraits<E>::EnumOptions();
        const auto it = std::ranges::find(options, name);
        if (it == options.end())
        {
            std::string expected;
            for (const std::string &option : options)
            {
                expected += expected.empty() ? option : ", " + option;
            }
            throw std::runtime_error(
                std::format("{}: unknown value '{}'. Expected one of: {}", caller, name, expected));
        }
        return static_cast<E>(std::distance(options.begin(), it));
    }

    template <typename E>
    std::string NameOf(const E value)
    {
        return nlohmann::json(value).template get<std::string>();
    }
}

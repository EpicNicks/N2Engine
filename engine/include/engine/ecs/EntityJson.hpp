#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    /**
     * Sets the fields of a component that `json` names, and leaves the others as they are. {"degrees": 50}, with a number,
     * true or false, {"x": 1, "y": 2} or [1, 2, 3] for what has letters, and a text for an asset (IO::AssetIdFromText, so main
     * thread only). A component of one unnamed value, such as Position, is that value. true changes nothing.
     * Returns what is wrong, a sentence each; the rest is set all the same. An Entity field is one of the wrongs: a handle means
     * nothing in a file.
     */
    [[nodiscard]] std::vector<std::string> SetFromJson(const ComponentDesc &desc, const nlohmann::json &json,
                                                       std::span<std::byte> component);

    /// The same form, with every field but those that hold an Entity
    [[nodiscard]] nlohmann::json ToJson(const ComponentDesc &desc, std::span<const std::byte> component);
}

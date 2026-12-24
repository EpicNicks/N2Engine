#pragma once

#include <memory>
#include <optional>
#include <string>

#include <math/UUID.hpp>

#include "engine/base/Asset.hpp"

namespace N2Engine::IO
{
    /**
     * A sub-asset reference, "res://models/robot.glb#mesh/Body": loads the model file before the '#' (or uses the loaded one)
     * and gives its sub-asset with the key after it, nullptr if there is none. Nullopt for a text with no '#' right after a
     * model file's extension, which is an ordinary path (a file or folder name may contain '#').
     */
    [[nodiscard]] std::optional<std::shared_ptr<Base::Asset>> LoadSubAssetReference(const std::string &reference);

    /// The UUID that text names: "" for none (ZERO), a built-in mesh by its name ("Cube"), a UUID in its usual spelling, or
    /// an asset by its path or sub-asset reference, which is loaded. Nullopt when there is no such asset. Main thread only.
    [[nodiscard]] std::optional<Math::UUID> AssetIdFromText(const std::string &text);

    /// The text for a UUID, the most readable of those AssetIdFromText takes. Loads nothing.
    [[nodiscard]] std::string AssetIdToText(const Math::UUID &uuid);
}

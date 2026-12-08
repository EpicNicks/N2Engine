#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/scripting/DeclarationEvaluator.hpp"
#include "engine/serialization/FieldInfo.hpp"

// What a script's comments tell the editor about its SerializableFields (editor protocol 1.45.0). A line
//
//     ---@field name type [min..max] Tooltip text
//
// names a field of SerializableFields; `type` is a LuaLS type name (number, integer, boolean, string, Vector2, Vector3,
// Vector4, Color) or a list of strings ("walk"|"run"), and the range and the tooltip are optional. The text is read from
// the source, never by running it, and only for the inspector of a host that edits: a running game never sees any of it.

namespace N2Engine::Scripting
{
    inline constexpr std::size_t MaxLuaAnnotationTooltipBytes = 1024;
    inline constexpr std::size_t MaxLuaAnnotationOptions = 64;

    struct LuaFieldAnnotation
    {
        std::string type;                 // empty for a list of strings
        std::vector<std::string> options; // the list of strings, as written
        std::optional<std::pair<double, double>> range;
        std::string tooltip;
    };

    /// The annotations of a script by field name; the first line for a name wins
    [[nodiscard]] std::map<std::string, LuaFieldAnnotation, std::less<>> ParseLuaFieldAnnotations(std::string_view source);

    /**
     * Adds a script's annotations to the fields its declaration gave. An annotation never contradicts the declaration: it
     * types a field the declaration leaves unknown, widens an integer default to a number, shows a vector as a colour
     * and a string as a list, and sets the range of a number and the tooltip of any field.
     */
    void ApplyLuaFieldAnnotations(std::vector<FieldInfo> &fields, const DeclarationResult &declaration,
                                  std::string_view source);
}

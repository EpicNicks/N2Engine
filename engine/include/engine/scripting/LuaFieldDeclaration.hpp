#pragma once

#include <string>
#include <string_view>

#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Scripting
{
    /// What the default of a script's SerializableFields entry is, as far as the editor's field kinds care (the
    /// shorthand `speed = 5` is its own default, `{ type = "int", default = 5 }` has one under `default`)
    enum class LuaDefaultKind
    {
        Other,
        Integer,
        Float,
        Bool,
        String,
        Vector3,
        Vector2,
        Vector4,
        Color
    };

    /// The `type` of a SerializableFields entry that holds a prefab asset (`enemy = { type = "Prefab" }`): stored in
    /// scriptData as the prefab's UUID string, injected as a Prefab handle (LuaPrefab.hpp), never with a default
    inline constexpr std::string_view PrefabFieldType = "Prefab";

    /// True for a type name a script can declare for a component reference: a component type scripts can add by name
    /// (Rigidbody, BoxCollider, ...), or a name ending in "Component"
    [[nodiscard]] bool IsLuaComponentType(const std::string &type);

    /// The editor field for one entry of a script's SerializableFields: `declaredType` is the entry's `type` string
    /// (empty when it has none), `defaultKind` what its default is. The one mapping LuaComponent::DescribeFields (a
    /// running instance) and the DeclarationEvaluator (a throwaway evaluation) both use, so the two cannot disagree.
    /// `replicated` is the entry's `replicated = true` (netcode stage B2): it sets FieldInfo::replicated when the field's
    /// kind is one a script field can replicate (IsLuaReplicableKind); any other kind is left unreplicated.
    [[nodiscard]] FieldInfo MakeLuaFieldInfo(const std::string &name, const std::string &declaredType,
                                             LuaDefaultKind defaultKind, bool replicated = false);

    /// The kinds a Lua field can replicate: bool, int, float, string and Vector3 (references and anything else stay
    /// local: a script's reference is a live handle, not a value)
    [[nodiscard]] constexpr bool IsLuaReplicableKind(const FieldKind kind) noexcept
    {
        return kind == FieldKind::Bool || kind == FieldKind::Int || kind == FieldKind::Float ||
               kind == FieldKind::String || kind == FieldKind::Vector3;
    }
}

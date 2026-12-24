#pragma once

// Entity components (docs/entities.html) as Lua values, for any Lua state: the game's own, and the ones parallel systems run
// in, which have no engine types. Not an engine header.

#include <cstddef>
#include <optional>
#include <string>

#include <sol/sol.hpp>

#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::Scripting
{
    /// Entity handles are integers in Lua: 0 is none
    [[nodiscard]] lua_Integer EntityToLua(ECS::Entity entity);
    [[nodiscard]] ECS::Entity EntityFromLua(lua_Integer value);

    /// Says that a state runs beside the game's, on any thread: asset fields then take no path there, only "" and a UUID,
    /// since looking an asset up is for the main thread
    void MarkWithoutAssets(lua_State *L);

    /// The letter of each number of a field ("xyzw" or "rgba"); empty for a kind that is one value
    [[nodiscard]] const char *FieldLetters(ECS::FieldKind kind);

    /// The field that is the component as far as Lua goes (Position's `value`): the only one, called "value", of a kind with
    /// letters. Null for any other type.
    [[nodiscard]] const ECS::FieldDesc *WholeField(const ECS::ComponentDesc &desc);

    /**
     * Writes the Lua value at `index` over a component's bytes, or says what is wrong with it (then some fields may have been
     * written). nil and true change nothing. A table names fields; the letters of a component that is one field go without
     * its name ({x = 1}), and so does an engine value (a Vector3 for Position). What it does not name stays as it is. Raises no Lua error.
     */
    [[nodiscard]] std::optional<std::string> ReadComponentValue(lua_State *L, int index, const ECS::ComponentDesc &desc,
                                                                std::byte *bytes);

    /// One field from the Lua value at `index`: a boolean, a number, an entity's integer, an asset's path, built-in
    /// name or UUID as a string ("" for none), an engine value of the kind, or a table of its letters or of its numbers in order. False for anything else, writing nothing.
    [[nodiscard]] bool ReadFieldValue(lua_State *L, int index, ECS::FieldKind kind, std::byte *field);

    /// A table of components by name, each a value ReadComponentValue takes, over the types' defaults; or what is wrong.
    /// Raises no Lua error.
    [[nodiscard]] std::optional<std::string> ReadEntityTemplate(lua_State *L, int index, ECS::EntityTemplate &with);

    /// Pushes a component as Lua sees it, for the game's own state: the engine value of a component that is one field, else a
    /// table by field name
    void PushComponentValue(lua_State *L, const ECS::ComponentDesc &desc, const std::byte *bytes);
}

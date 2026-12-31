#pragma once

#include <cstddef>
#include <string_view>

#include <profiler/Profiler.hpp>

struct lua_State;
struct lua_Debug;

/// What the profiler records of scripts (issue #644, docs/profiler.html): the scopes that scripts open themselves, and the names
/// of the functions the engine calls
namespace N2Engine::Scripting::ScriptProfile
{
    /// The name of a Lua function that C++ kept (an event's callback, a tween's), at stack index `index`: `label`, with the
    /// file and line of the function. Only while recording. `label` is best a string that stays where it is.
    [[nodiscard]] Profiling::NameId NameOfFunction(lua_State *L, int index, std::string_view label);
    /// The same for the function that a coroutine runs, begun or not
    [[nodiscard]] Profiling::NameId NameOfCoroutine(lua_State *thread);

    /// Notes the function that runs (Level::Functions). For the instruction budget's hook, with what Lua gave it.
    void Sample(lua_State *L, lua_Debug *info);

    /// Opens and closes a scope for a script (Profiler.Begin, Profiler.End). End without a Begin in the same callback says so
    /// once.
    void Begin(Profiling::NameId name);
    void End();
    /// Profiler.Measure: End also closes what was left open inside it, and does nothing when it is gone already
    void BeginMeasure(Profiling::NameId name);
    void EndMeasure();

    /// Every call into Lua (LuaBudgetScope) enters, and leaves with what it got: a scope that the call left open is closed
    /// then, with one warning for each name, and Profiler.End cannot close one of the call around it.
    struct Entry
    {
        std::size_t open = 0;
        std::size_t outerBase = 0;
    };
    [[nodiscard]] Entry Enter();
    void Leave(const Entry &entry);
}

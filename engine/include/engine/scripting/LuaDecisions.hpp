#pragma once

#include <sol/sol.hpp>

namespace N2Engine::Scripting
{
    /// Where InstallDecisions leaves, in the Lua registry, the function that describes what a script runs: given the script's
    /// table it returns a list with one table for each of its state machines and behaviour trees
    inline constexpr const char *kDescribeDecisions = "n2.describeDecisions";

    /**
     * Defines the globals StateMachine and BehaviourTree (docs/decisions.html): StateMachine.New(self, definition, field) and
     * BehaviourTree.New(self, definition, field) run a definition made of plain tables. Everything they remember is a short
     * text of names and whole numbers (Save, Load), which they keep in the script's string field of that name: a replicated
     * one is in rollback snapshots. It uses the base, math, string and table libraries, and Ordered.pairs
     * (InstallOrderedPairs), which must be there.
     */
    void InstallDecisions(sol::state_view lua);
}

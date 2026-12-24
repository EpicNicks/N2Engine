#pragma once

#include <string>
#include <vector>

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    class Entities;
}

namespace N2Engine::Scripting
{
    /**
     * Entity systems written in Lua (issue #563, docs/entities.html#lua-systems): each file in assets/entity-systems/ returns a
     * table that describes one. They run in the game's Lua state, one chunk after another on the main thread, with the whole script
     * API; one with `parallel = true` runs on several threads instead, in Lua states of its own (LuaParallelSystem).
     *
     * The files are read when a scene first has entities, and again for the next scene when they changed. A hot reload
     * replaces the system in the current scene. Main thread only. Nothing is loaded where scripts do not run
     * (LuaRuntime::RunsScripts).
     */
    class LuaSystems
    {
    public:
        static LuaSystems &Instance();

        /// Reads the files that are new or changed since the last time, and forgets those that are gone. What is wrong with
        /// one is logged, and it has no system. The components they describe can be found in ECS::ComponentTypes after it.
        void Load();
        /// Load, and the systems added to a new store, by the files' paths
        void AddTo(ECS::Entities &entities);

        /// The components that the files describe, by name, read without running them in the game's Lua state
        /// (ScriptDeclarationCache): for an editor, whose process runs no scripts. What cannot be read that way is left out
        /// or has its kind's plain default, and a sentence in `problems` says so.
        [[nodiscard]] static std::vector<ECS::ComponentDesc> DescribedComponents(std::vector<std::string> &problems);

        /// The systems that loaded, by their module names ("entity-systems.steer"), sorted
        [[nodiscard]] std::vector<std::string> Names() const;

    private:
        LuaSystems();
        ~LuaSystems();
        struct Impl;
        Impl *_impl; // lives for the process, as the Lua state its functions are in does
    };
}

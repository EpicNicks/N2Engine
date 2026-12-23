#pragma once

// A Lua entity system that asked for several threads (`parallel = true`, docs/entities.html#lua-parallel). Not an engine
// header. Each thread has a Lua state of its own, in which the system's file ran by itself: it has Lua's own libraries, no
// engine API and nothing of the game's state, and the states share nothing but the chunk each works on.
//
// So that the result does not depend on which thread got which chunk, a state cannot keep anything a script could see from
// one chunk to the next by accident: globals cannot be set, a variable outside `update` that it changed is an error and put
// back, math.random is not there, and every state has the same hash seed (the order of pairs). What a script puts into a
// table it made outside `update` is the one thing left; the docs say so.

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "LuaChunkView.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/scripting/LuaSandbox.hpp"

namespace N2Engine::Scripting
{
    class LuaParallelSystem
    {
    public:
        /// `source` is the file's text, `name` what its errors call it
        LuaParallelSystem(std::string source, std::string name, std::vector<LuaChunkView::Component> components,
                          const SandboxBudget &budget);
        ~LuaParallelSystem();
        LuaParallelSystem(const LuaParallelSystem &) = delete;
        LuaParallelSystem &operator=(const LuaParallelSystem &) = delete;

        /// Makes the states for this many threads, where they are missing. Not while Run runs. Throws std::runtime_error
        /// with what is wrong when the file fails without the engine API.
        void Prepare(unsigned threads);
        /// update(chunk, dt) in the state of the chunk's thread (ChunkView::Worker, below Prepare's `threads`). Throws
        /// std::runtime_error with the script's error. After one that reached a limit, runs that Prepare begins do nothing.
        void Run(const ECS::ChunkView &chunk);

        [[nodiscard]] std::size_t StateCount() const { return _states.size(); }

    private:
        struct State;
        std::string _source;
        std::string _name;
        std::vector<LuaChunkView::Component> _components;
        SandboxBudget _budget;
        std::vector<std::unique_ptr<State>> _states; // by worker
        std::atomic<bool> _limitReached = false;
        bool _stopped = false; // _limitReached, as the run began: so all of its chunks are treated alike
    };
}

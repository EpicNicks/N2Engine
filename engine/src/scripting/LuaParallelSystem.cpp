#include "LuaParallelSystem.hpp"

#include "LuaEntityValues.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <n2seed.h>
#include <sol/sol.hpp>

#include "engine/scripting/LuaDeterministic.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting
{
    namespace
    {
        // What the file runs in. `env` stays empty, so that every write to a global is caught and not only the first; reads
        // go to `globals`, whose own metatable answers for what is not there. The libraries are behind the same kind of
        // proxy. Returns env.
        constexpr std::string_view kEnvironment = R"lua(
            local error, setmetatable, type, pairs, tostring = error, setmetatable, type, pairs, tostring
            local docs = " (docs/entities.html#lua-parallel)"
            local function readOnly(real, what)
                return setmetatable({}, {
                    __index = real,
                    __newindex = function(_, key)
                        error("a parallel system cannot set " .. what .. "'" .. tostring(key) ..
                              "': every thread would have its own" .. docs, 2)
                    end,
                    __metatable = "protected",
                })
            end

            math.random = function()
                error("a parallel system has no math.random: every thread would have its own numbers" .. docs, 2)
            end
            math.randomseed = nil
            string.dump = nil

            local globals = {}
            for name, value in pairs(_G) do
                if type(value) == "table" then
                    globals[name] = readOnly(value, name .. ".")
                else
                    globals[name] = value
                end
            end
            for _, name in pairs({ "load", "loadstring", "loadfile", "dofile", "collectgarbage", "print", "warn", "base" }) do
                globals[name] = nil
            end
            for name in pairs(globals) do
                if name:sub(1, 4) == "sol." then
                    globals[name] = nil
                end
            end
            local env = readOnly(globals, "the global ")
            globals._G = env
            setmetatable(globals, {
                __index = function(_, name)
                    error("a parallel system has no '" .. tostring(name) .. "': only Lua's own functions" .. docs, 2)
                end,
            })
            return env
        )lua";

        /// Every state of a run must hash strings alike, or pairs would visit keys in an order that depends on the thread
        class FixedSeed
        {
        public:
            FixedSeed() : _enabled(n2lua_getseed(&_seed)) { n2lua_setseed(1, 0x563); }
            ~FixedSeed() { n2lua_setseed(_enabled, _seed); }
            FixedSeed(const FixedSeed &) = delete;
            FixedSeed &operator=(const FixedSeed &) = delete;

        private:
            unsigned long long _seed = 0;
            int _enabled;
        };
    }

    struct LuaParallelSystem::State
    {
        /// A variable outside a function: update's, or one of a function it can call
        struct Variable
        {
            int function = LUA_NOREF;
            int index = 0;
            int value = LUA_NOREF; // as the file left it
            std::string name;
        };

        std::unique_ptr<LuaSandbox> sandbox;
        int update = LUA_NOREF;
        std::vector<Variable> variables;
        LuaChunkView view; // before the sandbox goes: it lets go of its tables in the state

        [[nodiscard]] lua_State *L() const { return sandbox->State(); }

        /// The functions update can reach through variables, and every variable of theirs once
        void FindVariables()
        {
            std::set<const void *> seen;
            std::vector<int> functions{update};
            for (std::size_t next = 0; next < functions.size(); ++next)
            {
                for (int i = 1;; ++i)
                {
                    lua_rawgeti(L(), LUA_REGISTRYINDEX, functions[next]);
                    const char *const name = lua_iscfunction(L(), -1) != 0 ? nullptr : lua_getupvalue(L(), -1, i);
                    if (name == nullptr)
                    {
                        lua_pop(L(), 1);
                        break;
                    }
                    if (std::string_view(name) == "_ENV" || !seen.insert(lua_upvalueid(L(), -2, i)).second)
                    {
                        lua_pop(L(), 2);
                        continue;
                    }
                    const bool function = lua_type(L(), -1) == LUA_TFUNCTION;
                    const int value = luaL_ref(L(), LUA_REGISTRYINDEX);
                    lua_pop(L(), 1);
                    variables.push_back({.function = functions[next], .index = i, .value = value, .name = name});
                    if (function)
                    {
                        functions.push_back(value);
                    }
                }
            }
        }

        /// The first variable that a call changed. All are put back.
        [[nodiscard]] const Variable *PutBack()
        {
            const Variable *changed = nullptr;
            for (const Variable &variable : variables)
            {
                lua_rawgeti(L(), LUA_REGISTRYINDEX, variable.function);
                lua_getupvalue(L(), -1, variable.index);
                lua_rawgeti(L(), LUA_REGISTRYINDEX, variable.value);
                // NaN is not itself
                const bool same = lua_rawequal(L(), -1, -2) != 0 ||
                                  (lua_type(L(), -1) == LUA_TNUMBER && lua_rawequal(L(), -1, -1) == 0);
                if (!same)
                {
                    changed = changed != nullptr ? changed : &variable;
                    lua_setupvalue(L(), -3, variable.index);
                    lua_pop(L(), 2);
                }
                else
                {
                    lua_pop(L(), 3);
                }
            }
            return changed;
        }

        void Load(const std::string &source, const std::string &name, const SandboxBudget &budget,
                  const std::vector<LuaChunkView::Component> &components)
        {
            const bool deterministicMath = LuaRuntime::GetLuaSeed().has_value(); // as the game's own state has it
            {
                const FixedSeed seed;
                sandbox = LuaSandbox::Create(SandboxProfile::ParallelSystem);
            }
            MarkWithoutAssets(L());
            if (deterministicMath)
            {
                InstallDeterministicMath(sol::state_view(L()));
            }
            // Its value is left on the stack
            if (const SandboxOutcome made = sandbox->RunChunk(kEnvironment, "=parallel", budget, 1); !made.ok)
            {
                throw std::runtime_error(made.error);
            }
            sandbox->Arm(budget);
            int status = luaL_loadbufferx(L(), source.data(), source.size(), name.c_str(), "t");
            if (status == LUA_OK)
            {
                lua_pushvalue(L(), 1);
                lua_setupvalue(L(), -2, 1); // _ENV
                status = lua_pcall(L(), 0, 1, 0);
            }
            sandbox->Disarm();
            if (status != LUA_OK)
            {
                throw std::runtime_error(sandbox->FailureOutcome(status, "without the engine API").error);
            }
            // The game's state ran the same file and found a table with a function
            const int type = lua_type(L(), -1) == LUA_TTABLE ? (lua_pushliteral(L(), "update"), lua_rawget(L(), -2))
                                                            : LUA_TNIL;
            if (type != LUA_TFUNCTION)
            {
                throw std::runtime_error("without the engine API it returns no 'update' function");
            }
            update = luaL_ref(L(), LUA_REGISTRYINDEX);
            lua_settop(L(), 0);
            FindVariables();
            if (std::string error; !view.Make(L(), components, error))
            {
                throw std::runtime_error(error);
            }
        }
    };

    LuaParallelSystem::LuaParallelSystem(std::string source, std::string name,
                                         std::vector<LuaChunkView::Component> components, const SandboxBudget &budget) :
        _source(std::move(source)), _name(std::move(name)), _components(std::move(components)), _budget(budget)
    {
    }

    LuaParallelSystem::~LuaParallelSystem() = default;

    void LuaParallelSystem::Prepare(const unsigned threads)
    {
        _stopped = _limitReached;
        while (_states.size() < threads)
        {
            auto state = std::make_unique<State>();
            state->Load(_source, _name, _budget, _components);
            _states.push_back(std::move(state));
        }
    }

    void LuaParallelSystem::Run(const ECS::ChunkView &chunk)
    {
        if (_stopped)
        {
            return;
        }
        State &state = *_states.at(chunk.Worker());
        LuaSandbox &sandbox = *state.sandbox;
        lua_State *const L = state.L();
        lua_rawgeti(L, LUA_REGISTRYINDEX, state.update);
        sandbox.Arm(_budget);
        int status = LUA_OK;
        const bool ran = state.view.Run(chunk, status);
        sandbox.Disarm();
        std::string error;
        if (!ran)
        {
            const SandboxOutcome outcome = sandbox.FailureOutcome(status, "update");
            error = outcome.error;
            if (outcome.budgetExceeded || outcome.memoryExhausted)
            {
                _limitReached = true;
                error += ": it is stopped until its file changes or the scene starts again";
            }
            lua_settop(L, 0);
        }
        // Also after an error: the next chunk of this thread must not see it
        const State::Variable *const changed = state.PutBack();
        if (ran && changed != nullptr)
        {
            error = std::format("it changed '{}', a variable outside update: every thread has its own of it, so a parallel "
                                "system cannot keep anything there (docs/entities.html#lua-parallel)", changed->name);
        }
        if (!error.empty())
        {
            throw std::runtime_error(error);
        }
    }
}

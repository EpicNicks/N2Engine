#include "engine/scripting/LuaRuntime.hpp"
#include "LuaGuard.hpp"
#include "engine/scripting/LuaDecisions.hpp"
#include "engine/scripting/LuaDeterministic.hpp"
#include "engine/scripting/LuaPrefab.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "engine/io/ResourceLoader.hpp"
#include "engine/GameObject.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"

#include "engine/input/ActionMap.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/input/InputTypes.hpp"
#include "engine/input/InputBindingFactory.hpp"
#include "engine/input/InputDevice.hpp"
#include "engine/input/InputValue.hpp"
#include "engine/input/Input.hpp"
#include <n2seed.h>
#include "engine/plugins/PluginEvents.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"
#include "engine/scripting/ScriptDeclarationCache.hpp"

namespace N2Engine::Scripting
{
    namespace
    {
        using Detail::BudgetErrorText;
        using Detail::MemoryErrorText;

        std::atomic<LuaExecutionPolicy> g_executionPolicy{LuaExecutionPolicy::Run};

        constexpr const char *ExecutionRefusedText =
            "Lua is not run on this host: it reads script declarations only (LuaExecutionPolicy::DeclarationsOnly)";

        // The error object at `index` as text, without converting it: lua_tolstring on a number makes a new string,
        // an allocation that, at the memory cap and outside a protected call, goes down the panic path. A number is
        // read as a number (lua_tointeger/lua_tonumber leave the object as it is) and formatted into a C++ buffer.
        std::string ErrorValueText(lua_State *L, const int index)
        {
            const int type = lua_type(L, index);
            if (type == LUA_TSTRING)
            {
                std::size_t length = 0;
                const char *text = lua_tolstring(L, index, &length);
                return std::string(text, length);
            }
            if (type == LUA_TNUMBER)
            {
                char number[64];
                if (lua_isinteger(L, index))
                {
                    std::snprintf(number, sizeof(number), "%lld", static_cast<long long>(lua_tointeger(L, index)));
                }
                else
                {
                    std::snprintf(number, sizeof(number), "%.14g", static_cast<double>(lua_tonumber(L, index)));
                }
                return std::format("(a number error value: {})", number);
            }
            return std::format("(a {} error value)", lua_typename(L, type));
        }

        // What a log line may show of text that came from a script or a path: control characters replaced by '?',
        // cut at 100 bytes on a character boundary (the same rule as the editor host's SanitizeForLog)
        std::string SanitizeForLog(std::string_view text)
        {
            constexpr std::size_t MaxBytes = 100;
            bool truncated = false;
            if (text.size() > MaxBytes)
            {
                std::size_t cut = MaxBytes;
                while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
                {
                    --cut;
                }
                text = text.substr(0, cut);
                truncated = true;
            }
            std::string result;
            result.reserve(text.size() + 3);
            for (const char c : text)
            {
                const auto byte = static_cast<unsigned char>(c);
                result += byte < 0x20 || byte == 0x7F ? '?' : c;
            }
            if (truncated)
            {
                result += "...";
            }
            return result;
        }
    }

    namespace Detail
    {
        // lua_Alloc with a cap. When ptr is NULL, osize is a type tag (LUA_TSTRING...), not a size. A free or a shrink
        // always succeeds; a growth past the cap returns NULL, which Lua turns into a memory error (after one
        // emergency garbage collection and a retry).
        void *LuaCappedAlloc(void *userData, void *ptr, const std::size_t osize, const std::size_t nsize)
        {
            auto *guard = static_cast<LuaGuardState *>(userData);
            const std::size_t oldSize = ptr != nullptr ? osize : 0;
            // What the others hold. Never underflows: used includes oldSize of every live block
            const std::size_t others = guard->used >= oldSize ? guard->used - oldSize : 0;

            if (nsize == 0)
            {
                std::free(ptr);
                guard->used = others;
                return nullptr;
            }
#if defined(N2ENGINE_LUA_ALLOC_FAULT_HOOK)
            if (nsize > oldSize)
            {
                ++guard->growthRequests;
                if (guard->growthsAllowed != LuaGuardState::NoFault)
                {
                    if (guard->growthsAllowed == 0)
                    {
                        return nullptr;
                    }
                    --guard->growthsAllowed;
                }
            }
#endif
            if (nsize > oldSize && guard->cap != 0 && (others >= guard->cap || nsize > guard->cap - others))
            {
                return nullptr;
            }
            void *block = std::realloc(ptr, nsize);
            if (block == nullptr)
            {
                return nullptr; // the process is out of memory (the old block stays valid)
            }
            guard->used = others + nsize;
            if (nsize > oldSize)
            {
                Profiling::CountLuaBytes(nsize - oldSize);
            }
            guard->peak = std::max(guard->peak, guard->used);
            return block;
        }

        void InstallBudgetSandbox(sol::state_view lua)
        {
            // A script must not catch the budget error: pcall and xpcall hand it on. (After the budget runs out the hook
            // also raises on every instruction, so the code after a pcall dies anyway; this is the second barrier.)
            lua["__n2_is_budget_error"] = [](const sol::object &message) -> bool
            {
                return message.is<std::string>() && message.as<std::string>().find(BudgetErrorText) != std::string::npos;
            };
            lua.script(R"(
            local rawPcall, rawXpcall = pcall, xpcall
            local isBudgetError = __n2_is_budget_error
            __n2_is_budget_error = nil
            local function check(ok, ...)
                if not ok and isBudgetError((...)) then
                    error((...), 0)
                end
                return ok, ...
            end
            pcall = function(...) return check(rawPcall(...)) end
            -- Lua calls a message handler where the error is raised, before unwinding. The budget error is raised in
            -- the count hook, and the VM runs hooks with hooks off (luaD_hook clears allowhook until the hook
            -- returns), so a script's handler called there would run uncounted: `xpcall(f, function() while true do
            -- end end)` would never end. The script's handler is therefore never handed a budget error; this small
            -- wrapper (which runs a few instructions and calls no script code for it) hands it on unchanged.
            local isFunction = type
            xpcall = function(f, handler, ...)
                if isFunction(handler) ~= "function" then
                    return check(rawXpcall(f, handler, ...)) -- xpcall's own argument error
                end
                return check(rawXpcall(f, function(message)
                    if isBudgetError(message) then
                        return message
                    end
                    return handler(message)
                end, ...))
            end

            -- The VM runs a __gc finalizer with its debug hooks off, so the instruction budget cannot see into it:
            -- scripts get no finalizers. (Lua registers one only if __gc is in the metatable at setmetatable.)
            local rawSetmetatable, rawGet, typeOf = setmetatable, rawget, type
            setmetatable = function(t, mt)
                if typeOf(mt) == "table" and rawGet(mt, "__gc") ~= nil then
                    error("__gc metamethods are not available to scripts", 2)
                end
                return rawSetmetatable(t, mt)
            end
            )");
        }

        void PrepareThreadHook(lua_State *thread)
        {
            const LuaGuardState *guard = LuaGuardState::Of(thread);
            if (guard->entryLimit == 0 && !guard->Sampling())
            {
                if (lua_gethookmask(thread) != 0)
                {
                    lua_sethook(thread, nullptr, 0, 0);
                }
                return;
            }
            // Set only when it differs: lua_sethook restarts the thread's countdown, and the countdown of a coroutine
            // that yields is charged by ChargeThread after each run, not dropped
            const int step = static_cast<int>(guard->step);
            if (lua_gethook(thread) != &LuaGuardState::CountHook || lua_gethookmask(thread) != LUA_MASKCOUNT ||
                lua_gethookcount(thread) != step)
            {
                lua_sethook(thread, &LuaGuardState::CountHook, LUA_MASKCOUNT, step);
            }
        }

        bool ChargeThread(lua_State *thread)
        {
            LuaGuardState *guard = LuaGuardState::Of(thread);
            const int uncounted = TakeUncountedInstructions(thread);
            if (guard->entryLimit == 0)
            {
                return false;
            }
            if (!guard->exhausted)
            {
                guard->remaining -= uncounted;
                if (guard->remaining <= 0)
                {
                    // As the count hook does when the budget runs out (see CountHook)
                    guard->exhausted = true;
                    guard->step = 1;
                }
            }
            return guard->exhausted;
        }

        namespace
        {
            // The budget error, raised in the thread that resumed (or closed) a coroutine: the error the count hook
            // raises, and from now on that thread's hook fires on every instruction, as the count hook arranges for
            // the thread it runs in
            int RaiseBudgetError(lua_State *L)
            {
                const LuaGuardState *guard = LuaGuardState::Of(L);
                lua_sethook(L, &LuaGuardState::CountHook, LUA_MASKCOUNT, 1);
                return luaL_error(L, "%s of %I", BudgetErrorText.data(), static_cast<lua_Integer>(guard->entryLimit));
            }

            // coroutine.resume and coroutine.close; upvalue 1 is the library's own function. Both run Lua code in the
            // coroutine (its body, or its pending to-be-closed variables). A coroutine that ran out of budget makes
            // resume return false and the error, and close the same: handed on instead, as the sandbox's pcall does.
            // No C++ object lives in this frame: a Lua error leaves it by longjmp.
            int GuardedThreadCall(lua_State *L)
            {
                lua_State *thread = lua_tothread(L, 1); // null when the argument is no coroutine: the library's error
                if (thread == L)
                {
                    thread = nullptr; // the running coroutine itself: the library refuses it, and its count runs on
                }
                if (thread != nullptr)
                {
                    PrepareThreadHook(thread);
                }
                lua_pushvalue(L, lua_upvalueindex(1));
                lua_insert(L, 1);
                lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
                const bool spent = thread != nullptr && ChargeThread(thread);
                if (spent || LuaGuardState::Of(L)->exhausted)
                {
                    return RaiseBudgetError(L);
                }
                return lua_gettop(L);
            }

            // What coroutine.wrap returns: upvalue 1 is the library's wrapper function, upvalue 2 its coroutine. The
            // library's function raises the coroutine's error itself (after closing it, which runs its pending
            // to-be-closed variables in the coroutine), so it is called protected, charged, and its error raised again.
            int GuardedWrapped(lua_State *L)
            {
                lua_State *thread = lua_tothread(L, lua_upvalueindex(2));
                if (thread == L)
                {
                    thread = nullptr;
                }
                if (thread != nullptr)
                {
                    PrepareThreadHook(thread);
                }
                lua_pushvalue(L, lua_upvalueindex(1));
                lua_insert(L, 1);
                const int status = lua_pcall(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
                const bool spent = thread != nullptr && ChargeThread(thread);
                if (spent || LuaGuardState::Of(L)->exhausted)
                {
                    return RaiseBudgetError(L);
                }
                if (status != LUA_OK)
                {
                    return lua_error(L); // the error object the library raised, unchanged
                }
                return lua_gettop(L);
            }

            // coroutine.wrap; upvalue 1 is the library's own. The library's wrapper keeps its coroutine as its first
            // upvalue (lcorolib.c, luaB_cowrap), read here with the C API's lua_getupvalue.
            int GuardedWrap(lua_State *L)
            {
                lua_pushvalue(L, lua_upvalueindex(1));
                lua_insert(L, 1);
                lua_call(L, lua_gettop(L) - 1, 1);
                if (lua_getupvalue(L, -1, 1) == nullptr || lua_type(L, -1) != LUA_TTHREAD)
                {
                    return luaL_error(L, "coroutine.wrap: the library's wrapper has no coroutine");
                }
                lua_pushcclosure(L, &GuardedWrapped, 2);
                return 1;
            }
        }

        void InstallCoroutineGuards(sol::state_view lua)
        {
            lua_State *L = lua.lua_state();
            lua_getglobal(L, "coroutine");
            for (const char *name : {"resume", "close"})
            {
                lua_getfield(L, -1, name);
                lua_pushcclosure(L, &GuardedThreadCall, 1);
                lua_setfield(L, -2, name);
            }
            lua_getfield(L, -1, "wrap");
            lua_pushcclosure(L, &GuardedWrap, 1);
            lua_setfield(L, -2, "wrap");
            lua_pop(L, 1);
        }
    }

    LuaRuntime *LuaRuntime::_instance = nullptr;

    LuaRuntime& LuaRuntime::Instance()
    {
        if (!_instance)
        {
            _instance = new LuaRuntime();
        }
        return *_instance;
    }

    bool LuaRuntime::HasInstance()
    {
        return _instance != nullptr;
    }

    void LuaRuntime::SetExecutionPolicy(const LuaExecutionPolicy policy)
    {
        g_executionPolicy.store(policy);
    }

    LuaExecutionPolicy LuaRuntime::GetExecutionPolicy()
    {
        return g_executionPolicy.load();
    }

    void LuaRuntime::Destroy()
    {
        Plugins::PluginEvents::DropSubscribers(); // they are functions of the state
        delete _instance;
        _instance = nullptr;
    }

    void LuaRuntime::SetLuaSeed(const std::optional<std::uint64_t> seed)
    {
        n2lua_setseed(seed.has_value() ? 1 : 0, seed.value_or(0));
        if (_instance != nullptr && _instance->_stateLuaSeed != seed)
        {
            Logger::Warn("determinism.luaSeed changed after the Lua state was created; it applies after a restart");
        }
    }

    std::optional<std::uint64_t> LuaRuntime::GetLuaSeed()
    {
        unsigned long long seed = 0;
        if (n2lua_getseed(&seed) != 0)
        {
            return static_cast<std::uint64_t>(seed);
        }
        return std::nullopt;
    }

    LuaRuntime::LuaRuntime()
        : _stateLuaSeed(GetLuaSeed()),
          _guard(std::make_unique<Detail::LuaGuardState>()),
          _lua(&Detail::LuaGuardState::Panic, &Detail::LuaCappedAlloc, _guard.get())
    {
        _guard->state = _lua.lua_state();
        _guard->sampled = true;
        _guard->Arm();

        // Keeps alive, for the life of the state, the string sol looks its default error handler up by (a global named
        // with it, set by sol::state): each lookup then finds the string instead of making it, so it allocates nothing
        // (where Lua's errors are C++ exceptions, the web build and MSVC Debug, a lookup that failed to allocate inside
        // one of sol's noexcept constructors would end the process even in a protected call)
        lua_pushstring(_lua.lua_state(), sol::detail::default_handler_name());
        luaL_ref(_lua.lua_state(), LUA_REGISTRYINDEX);

        // No package library: the engine's require (SetupModuleSystem) loads modules through ResourceLoader,
        // and package only added ways around it (loadlib and the C searchers load native code; searchpath
        // and the file searcher open arbitrary paths)
        _lua.open_libraries(
            sol::lib::base,
            sol::lib::math,
            sol::lib::string,
            sol::lib::table,
            // Lua's coroutines, under the budget: resume, wrap and close are replaced below (InstallCoroutineGuards)
            sol::lib::coroutine
        );

        // Scripts are project content, so they get no way past the asset pipeline: no reading files
        // (dofile/loadfile) and no binary chunks, whose crafted bytecode can corrupt the VM. load keeps
        // working for source text. (RunSource applies the same rule to the engine's own loading.)
        _lua.script(R"(
            dofile = nil
            loadfile = nil

            local rawLoad = load
            local find = string.find
            load = function(chunk, chunkname, mode, ...)
                -- Never "b". A mode without "t" (e.g. "b") allows nothing, as natively it rejects text.
                local textMode = (mode == nil or find(mode, "t", 1, true)) and "t" or ""
                -- Pass env on only if given: load treats an explicit nil env as "no globals"
                if select('#', ...) > 0 then
                    return rawLoad(chunk, chunkname, textMode, ...)
                end
                return rawLoad(chunk, chunkname, textMode)
            end
        )");

        // pcall, xpcall and setmetatable (shared with the declaration evaluator, which has its own state)
        Detail::InstallBudgetSandbox(_lua);
        // Each coroutine is a Lua thread with hooks of its own: it runs under the entry's count hook and is charged
        Detail::InstallCoroutineGuards(_lua);

        // The order-stable iteration helper is in every state. The engine-owned math functions replace Lua's own (the C
        // library's, whose last bits differ between platforms) exactly when the seed is set: determinism.luaSeed is the
        // project's switch for reproducible Lua, and the Deterministic network preset requires it
        InstallOrderedPairs(_lua);
        InstallDecisions(_lua); // StateMachine and BehaviourTree
        _deterministicMath = InstallDeterministicMathIfSeeded(_lua);
    }

    LuaRuntime::~LuaRuntime() = default;

    void LuaRuntime::SetLimits(const LuaLimits &limits)
    {
        _guard->cap = limits.maxBytes;
        _guard->limit = limits.instructionsPerEntry;
        if (_guard->depth == 0)
        {
            _guard->Arm();
        }
        // Inside an entry the new budget applies from the next one: this entry keeps counting down its own
    }

    LuaLimits LuaRuntime::GetLimits() const
    {
        return {_guard->limit, _guard->cap};
    }

    std::size_t LuaRuntime::GetMemoryUsed() const
    {
        return _guard->used;
    }

    std::string LuaRuntime::LimitAwareError(const std::string_view message, const bool memoryError) const
    {
        if (_guard->exhausted)
        {
            // The text the count hook raises
            return std::format("{} of {}", BudgetErrorText, _guard->entryLimit);
        }
        if (memoryError)
        {
            return std::string(MemoryErrorText); // what Lua's preregistered memory error message says
        }
        return std::string(message);
    }

    std::uint64_t LuaRuntime::PanicCount() const
    {
        return _guard->panics;
    }

    void LuaRuntime::RecoverAfterPanic(const std::uint64_t panicsBefore)
    {
        if (_guard->panics != panicsBefore)
        {
            // The panic function left the error object and padding on the stack (see Panic), and the frames the
            // exception unwound may have popped some of it (the message handler of a protected call). Nothing on the
            // stack is anyone's any more: back to the empty base.
            lua_settop(_lua.lua_state(), 0);
        }
    }

    bool LuaRuntime::IsLimitError(const std::string_view message)
    {
        return message.find(BudgetErrorText) != std::string_view::npos ||
               message.find(MemoryErrorText) != std::string_view::npos;
    }

    bool LuaRuntime::ShouldLogLimitError(const std::string &key)
    {
        return _limitLogged.insert(key).second;
    }

    void LuaRuntime::BeginEntry(const std::uint64_t raisedTo)
    {
        if (_guard->depth++ == 0)
        {
            _guard->Arm(raisedTo);
        }
    }

    void LuaRuntime::EndEntry(const int outerDepth)
    {
        // Restore the depth the scope found, not "one less": an error raised under a Lua protected call jumps over the
        // C++ frames in between (Lua is C), so scopes opened inside it never ran their destructors. Counting them down
        // one by one would leave the depth raised for good and the budget never refilled.
        _guard->depth = outerDepth;
        if (outerDepth == 0)
        {
            // (No lua_closethread here for a panic: Panic repairs the thread. Resetting the thread here wiped the stack
            // under a result the caller still held, such as the one RunSource returns, or under a Lua call still running
            // when the outermost scope was opened by a binding a script called.)
            // Back to a full budget, so C++ that touches Lua outside any scope never meets the exhausted one
            _guard->Arm();
        }
    }

    LuaBudgetScope::LuaBudgetScope(const std::uint64_t raisedTo)
        : _outerDepth(LuaRuntime::Instance()._guard->depth)
    {
        LuaRuntime::Instance().BeginEntry(raisedTo);
        if constexpr (Profiling::kRecorderBuilt)
        {
            _profile = ScriptProfile::Enter();
        }
    }

    LuaBudgetScope::~LuaBudgetScope()
    {
        if constexpr (Profiling::kRecorderBuilt)
        {
            ScriptProfile::Leave(_profile);
        }
        LuaRuntime::Instance().EndEntry(_outerDepth);
    }

    namespace
    {
        struct ProtectedBody
        {
            const std::function<void()> *body;
            std::string error;
        };

        int ProtectedTrampoline(lua_State *L)
        {
            auto *call = static_cast<ProtectedBody *>(lua_touserdata(L, 1));
            try
            {
                (*call->body)();
            }
            catch (const std::exception &e)
            {
                call->error = e.what();
            }
            catch (...)
            {
                call->error = "unknown error";
            }
            return 0;
        }
    }

    bool LuaRuntime::ReserveReferences(const int count, std::string &error)
    {
        constexpr int MaxReserve = 16;
        const int wanted = std::clamp(count, 1, MaxReserve);
        lua_State *L = _lua.lua_state();
        if (Detail::CountFreeRegistrySlots(L, wanted) >= wanted)
        {
            return true;
        }
        // Take `wanted` references (each luaL_ref reuses a free slot or grows the registry) and give them all back:
        // the registry then holds that many free slots, and luaL_ref takes one without allocating. In a protected
        // call, so a growth that fails is the memory error here. Plain ints and C calls only in the body: an error
        // abandons it without running destructors. What was taken before an error is given back below.
        int refs[MaxReserve];
        volatile int made = 0;
        const bool reserved = ProtectedCall(
            [&]
            {
                while (made < wanted)
                {
                    lua_pushboolean(L, 1);
                    refs[made] = luaL_ref(L, LUA_REGISTRYINDEX);
                    made = made + 1;
                }
            },
            error);
        for (int i = 0; i < made; ++i)
        {
            luaL_unref(L, LUA_REGISTRYINDEX, refs[i]);
        }
        return reserved;
    }

    bool LuaRuntime::ProtectedCall(const std::function<void()> &body, std::string &error)
    {
        const LuaBudgetScope budget;
        lua_State *L = _lua.lua_state();
        ProtectedBody call{&body, {}};
        lua_pushcfunction(L, &ProtectedTrampoline);
        lua_pushlightuserdata(L, &call);
        const int status = lua_pcall(L, 1, 0, 0);
        if (status != LUA_OK)
        {
            // Not read from the stack when the budget or the memory cap was hit: the error unwound the body's C++
            // frames, and where those run destructors on the way that pop the stack (MSVC runs C++ destructors on a
            // longjmp), Lua copies the wrong slot as the error object. Seen in the MSVC Debug build: the error text
            // was the key the body was reading, not the budget error.
            if (_guard->exhausted)
            {
                error = LimitAwareError({});
            }
            else if (status == LUA_ERRMEM)
            {
                error = std::string(MemoryErrorText);
            }
            else
            {
                error = ErrorValueText(L, -1);
            }
            lua_pop(L, 1);
            return false;
        }
        if (!call.error.empty())
        {
            error = LimitAwareError(call.error);
            return false;
        }
        return true;
    }

    sol::protected_function_result LuaRuntime::RunSource(const std::string_view source, const std::string &chunkName)
    {
        if (!RunsScripts())
        {
            // The one door through which the engine runs script text (RunChunk, RunFile, require and module loading
            // come here): shut, answered as a load failure so every caller reports it as one. Nothing is compiled.
            lua_State *state = _lua.lua_state();
            lua_pushstring(state, ExecutionRefusedText);
            return sol::protected_function_result(state, lua_absindex(state, -1), 0, 1,
                                                  static_cast<sol::call_status>(LUA_ERRSYNTAX));
        }
        // Text only: a project .lua asset holding precompiled bytecode would otherwise run as-is
        const LuaBudgetScope budget;
        // What sol's safe_script does, with Lua's own API: safe_script builds a sol::protected_function, whose
        // constructor looks up sol's default error handler (the traceback function the state registered) through a
        // noexcept path. Outside any protected call that lookup can fail at the memory cap, and the panic function's
        // exception then meets a noexcept frame of sol's (std::terminate) instead of reaching a catch. Here the lookup
        // is one lua_getglobal in this function, whose exception goes to the caller's catch. Loading is protected by
        // Lua itself; the call is a plain lua_pcall with that handler, and the result is sol's own stack-based result.
        lua_State *L = _lua.lua_state();
        const int base = lua_gettop(L);
        lua_getglobal(L, sol::detail::default_handler_name()); // base + 1: the handler, or nil
        const int handlerIndex = base + 1;
        const Profiling::Scope profile(Profiling::IsRecording() ? Profiling::RegisterName(Profiling::Category::Loading, "Run script file", chunkName)
                                                                : 0);
        const int loadStatus = luaL_loadbufferx(L, source.data(), source.size(), chunkName.c_str(), "t");
        if (loadStatus != LUA_OK)
        {
            lua_remove(L, handlerIndex); // the error object is left where the handler was
            return sol::protected_function_result(L, lua_absindex(L, -1), 0, 1, static_cast<sol::call_status>(loadStatus));
        }
        int callStatus = LUA_OK;
        try
        {
            callStatus = lua_pcall(L, 0, LUA_MULTRET, lua_isnil(L, handlerIndex) ? 0 : handlerIndex);
        }
        catch (const std::exception &e)
        {
            // A C++ exception that came through the call (not an error Lua raised): reported as an error, as sol does
            lua_pushstring(L, e.what());
            lua_remove(L, handlerIndex);
            return sol::protected_function_result(L, lua_gettop(L), 0, 1, sol::call_status::runtime);
        }
        lua_remove(L, handlerIndex); // the function's results, from base + 1, are all that is left above the base
        const int returnCount = lua_gettop(L) - base;
        return sol::protected_function_result(L, base + 1, returnCount, returnCount,
                                              static_cast<sol::call_status>(callStatus));
    }

    sol::protected_function_result LuaRuntime::RunChunk(const std::string_view source, const std::string &chunkName)
    {
        sol::protected_function_result result = RunSource(source, chunkName);
        if (!result.valid() || result.return_count() <= 1)
        {
            return result;
        }
        // Keep the first value only: the result no longer pops the others, they are dropped here (no allocation)
        lua_State *L = result.lua_state();
        const int first = result.stack_index();
        result.abandon();
        lua_settop(L, first);
        return sol::protected_function_result(L, first, 1, 1, sol::call_status::ok);
    }

    std::string LuaRuntime::ErrorText(const sol::protected_function_result &result)
    {
        return ErrorValueText(result.lua_state(), result.stack_index());
    }

    bool LuaRuntime::Initialize()
    {
        if (_initializeResult.has_value())
        {
            return *_initializeResult;
        }

        try
        {
            RegisterBindings();
        }
        catch (const std::exception &e)
        {
            Logger::Error(std::format("LuaRuntime failed to initialize: {}", e.what()));
            _initializeResult = false;
            return false;
        }

        Logger::Info("LuaRuntime initialized with all bindings");
        _initializeResult = true;
        return true;
    }

    void LuaRuntime::RegisterBindings()
    {
        Bindings::BindMath(*this);
        Bindings::BindCore(*this);
        Bindings::BindUtility(*this);

        // Gameplay systems
        Bindings::BindPhysics(*this);
        Bindings::BindPhysics2D(*this);
#if N2ENGINE_NETWORK_ENABLED
        Bindings::BindNetworkInterest(*this);
#endif
        Bindings::BindAudio(*this);
        Bindings::BindSaveData(*this);
        Bindings::BindPlayerConfig(*this);
        Bindings::BindPlugins(*this);

        // Input & Events
        Bindings::BindInput(*this);
        Bindings::BindEvents(*this);

        // Engine services
        Bindings::BindTime(*this);
#if N2ENGINE_NETWORK_ENABLED
        Bindings::BindNetwork(*this);
#endif
        Bindings::BindDebug(*this);
        Bindings::BindProfiler(*this);
        Bindings::BindApplication(*this);
        Bindings::BindWindow(*this);
        Bindings::BindScreen(*this);
        Bindings::BindCamera(*this);
        Bindings::BindComponents(*this);
        Bindings::BindGeometry2D(*this);
        Bindings::BindEntities(*this);
        Bindings::BindNavigation(*this);
        Bindings::BindAnimation(*this);
        Bindings::BindTweens(*this);
        Bindings::BindPrefab(*this);
        Bindings::BindUI(*this);

        SetupModuleSystem();

        // Types bound with sol::call_constructor are constructed as T(...); engine-api.lua also documents
        // T.new(...), which sol doesn't add on its own, so alias it to the call constructor
        _lua.script(R"(
            for _, name in ipairs({ "Vector2", "Vector3", "Vector4", "Quaternion", "Color", "PhysicsMaterial", "BoundingBox", "Ray" }) do
                local T = _G[name]
                if T ~= nil and T.new == nil then
                    T.new = function(...) return T(...) end
                end
            end
        )");
    }

    bool LuaRuntime::RunFile(const IO::ResourcePath &path)
    {
        const auto script = IO::ResourceLoader::Instance().Load<LuaScript>(path);
        if (!script)
        {
            Logger::Error(std::format("Lua script not found: {}", path.ToString()));
            return false;
        }

        const auto result = RunChunk(script->GetSourceCode(), path.ToString());
        if (!result.valid())
        {
            const std::string error = LimitAwareError(ErrorText(result), result.status() == sol::call_status::memory);
            if (!IsLimitError(error) || ShouldLogLimitError(path.ToString()))
            {
                Logger::Error(std::format("Error running {}: {}", path.ToString(), error));
            }
            return false;
        }
        return true;
    }

    void LuaRuntime::SetupModuleSystem()
    {
        _lua["require"] = [this](const std::string &moduleName) -> sol::object
        {
            if (auto it = _loadedModules.find(moduleName); it != _loadedModules.end())
            {
                return it->second;
            }

            std::string pathStr = moduleName;
            std::ranges::replace(pathStr, '.', '/');
            IO::ResourcePath path(IO::PathType::Resource, pathStr + ".lua");

            auto script = IO::ResourceLoader::Instance().Load<LuaScript>(path);
            if (!script)
            {
                Logger::Error(std::format("Failed to require module: {}", moduleName));
                return sol::lua_nil;
            }

            return LoadScriptAsModule(path, script.get());
        };

        _lua["_loaded_modules"] = [this]() -> std::vector<std::string>
        {
            std::vector<std::string> names;
            for (const auto &name : _loadedModules | std::views::keys)
            {
                names.push_back(name);
            }
            return names;
        };
    }

    std::string LuaRuntime::PathToModuleName(const IO::ResourcePath &path)
    {
        std::string moduleName = path.GetPath();

        if (moduleName.ends_with(".lua"))
        {
            moduleName = moduleName.substr(0, moduleName.length() - 4);
        }

        std::ranges::replace(moduleName, '/', '.');

        return moduleName;
    }

    sol::table LuaRuntime::LoadScriptAsModule(const IO::ResourcePath &path, LuaScript *script)
    {
        std::string moduleName = PathToModuleName(path);
        // A new empty table, made in a protected call: at the memory cap an allocation outside one would go down the
        // panic path (from ReloadModule, which no Lua call protects). On failure it is an invalid table (nil to Lua).
        const auto emptyTable = [this]
        {
            sol::table table;
            std::string error;
            // Free registry slots first: the table's reference is made by a noexcept sol constructor, which where Lua's
            // errors are C++ exceptions (the web build, MSVC Debug) ends the process if the registry cannot grow
            if (ReserveReferences(2, error))
            {
                ProtectedCall([&] { table = _lua.create_table(); }, error);
            }
            return table;
        };

        auto result = RunChunk(script->GetSourceCode(), path.ToString());

        if (!result.valid())
        {
            const std::string error = LimitAwareError(ErrorText(result), result.status() == sol::call_status::memory);
            if (!IsLimitError(error) || ShouldLogLimitError(path.ToString()))
            {
                Logger::Error(std::format("Failed to load module {}: {}", moduleName, error));
            }
            return emptyTable();
        }

        // The chunk's table and the module map's copy of it are references made outside a protected call (a stack
        // value to a reference, a reference copy: luaL_ref, which at the memory cap with no free registry slot would
        // end the process): free slots first, two for the two references and as many again as margin for temporaries
        std::string reserveError;
        if (!ReserveReferences(4, reserveError))
        {
            _loadedModules.erase(moduleName);
            const std::string error = LimitAwareError(reserveError);
            if (!IsLimitError(error) || ShouldLogLimitError(path.ToString()))
            {
                Logger::Error(std::format("Failed to load module {}: {}", moduleName, error));
            }
            return sol::table{};
        }

        sol::table moduleTable;

        if (result.return_count() > 0 && result[0].is<sol::table>())
        {
            moduleTable = result[0];
        }
        else
        {
            moduleTable = emptyTable();
        }

        if (!moduleTable.valid())
        {
            // The empty table could not be made (the memory cap): nothing is stored, so a later require runs the
            // module again instead of being handed nil as the module
            _loadedModules.erase(moduleName);
            Logger::Error(std::format("Failed to load module {}: {}", moduleName, MemoryErrorText));
            return moduleTable;
        }
        _loadedModules[moduleName] = moduleTable;
        Logger::Info(std::format("Loaded Lua module: {}", moduleName));

        return moduleTable;
    }

    sol::optional<sol::table> LuaRuntime::GetModule(const std::string &moduleName)
    {
        const auto it = _loadedModules.find(moduleName);
        if (it == _loadedModules.end())
        {
            return sol::nullopt;
        }
        // The copy is a registry reference made outside a protected call (a protected one is no safer where Lua's
        // errors are C++ exceptions, the web build and MSVC Debug: sol's constructor is noexcept): free slots first,
        // and at the memory cap that is an error here
        std::string error;
        if (!ReserveReferences(2, error))
        {
            Logger::Warn(std::format("Module {} could not be read: {}", SanitizeForLog(moduleName),
                                     LimitAwareError(error)));
            return sol::nullopt;
        }
        return sol::optional<sol::table>(it->second);
    }

    void LuaRuntime::ReloadModule(const IO::ResourcePath &path, LuaScript *script)
    {
        if (!RunsScripts())
        {
            // Nothing runs, not even as a module: the cache forgets the path's older sources and the components that
            // read declarations from it read the new source's (a hit when it was seen before, an evaluation otherwise)
            auto &cache = ScriptDeclarationCache::Instance();
            if (script != nullptr)
            {
                cache.Refresh(path, script->GetSourceCode());
            }
            cache.NotifyReloaded(PathToModuleName(path));
            Logger::Info(std::format("Reloaded module (declarations only): {}", PathToModuleName(path)));
            return;
        }

        // The module run and every component's reload callback share one budget
        const LuaBudgetScope budget;
        std::string moduleName = PathToModuleName(path);

        _loadedModules.erase(moduleName);
        // A hot reload is an outermost entry no Lua call protects (a client's WriteTextAsset on the editor host): a C++
        // exception from it (an allocation outside a protected call failing at the memory cap, which comes down the
        // panic path) is reported here instead of leaving into the host's command handling, and one failing reload
        // callback does not stop the others. (A sol reference made outside a protected call is noexcept, so nothing
        // could catch its failure: each such site reserves free registry slots first, ReserveReferences.)
        const auto guarded = [this, &moduleName](const auto &step)
        {
            const std::uint64_t panicsBefore = PanicCount();
            try
            {
                step();
            }
            catch (const std::exception &e)
            {
                RecoverAfterPanic(panicsBefore);
                Logger::Error(std::format("Reloading module {} failed: {}", SanitizeForLog(moduleName),
                                          SanitizeForLog(e.what())));
            }
            catch (...)
            {
                RecoverAfterPanic(panicsBefore);
                Logger::Error(std::format("Reloading module {} failed", SanitizeForLog(moduleName)));
            }
        };
        guarded([&] { LoadScriptAsModule(path, script); });

        // Notify callbacks. Iterate a copy: a callback can register or unregister callbacks
        // (LuaComponent::ReloadScript may call SetScript), which would invalidate the live vector
        if (auto it = _reloadCallbacks.find(moduleName); it != _reloadCallbacks.end())
        {
            const auto callbacks = it->second;
            for (const auto &entry : callbacks)
            {
                guarded([&] { entry.callback(); });
            }
        }

        Logger::Info(std::format("Reloaded module: {}", moduleName));
    }

    void LuaRuntime::RegisterReloadCallback(const std::string &moduleName, std::function<void()> callback,
                                            const void *owner)
    {
        _reloadCallbacks[moduleName].push_back({owner, std::move(callback)});
    }

    void LuaRuntime::UnregisterReloadCallbacks(const void *owner)
    {
        if (!owner)
        {
            return;
        }
        for (auto &callbacks : _reloadCallbacks | std::views::values)
        {
            std::erase_if(callbacks, [owner](const ReloadCallback &entry) { return entry.owner == owner; });
        }
    }

    void LuaRuntime::ClearReloadCallbacks(const std::string &moduleName)
    {
        _reloadCallbacks.erase(moduleName);
    }
}

#if defined(N2ENGINE_LUA_ALLOC_FAULT_HOOK)
// For the tests only (declared in the test files that use them; the macro is defined for the engine target only when
// N2ENGINE_BUILD_TESTS is on, so a shipped build has neither these nor the check in the allocator): the first
// `allowed` growth allocations of the state succeed and every later one fails, as at the memory cap, until the
// allowance is set back to UINT64_MAX. A test then makes the registry's growth the failing allocation of the path
// under test.
namespace N2Engine::Scripting::Detail
{
    void SetGrowthAllowanceForTest(lua_State *L, const std::uint64_t allowed)
    {
        LuaGuardState::Of(L)->growthsAllowed = allowed;
    }

    // Growth allocations asked for so far (refused ones included)
    std::uint64_t GrowthRequestsForTest(lua_State *L)
    {
        return LuaGuardState::Of(L)->growthRequests;
    }
}
#endif

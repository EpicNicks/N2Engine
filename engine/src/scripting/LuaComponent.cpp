#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaDecisions.hpp"
#include "engine/scripting/LuaJson.hpp"
#include "engine/scripting/LuaPrefab.hpp"
#include "engine/scripting/LuaFieldDeclaration.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/LuaScript.hpp"
#include "engine/scripting/LuaTickStateLint.hpp"
#include "engine/scripting/ScriptCallback.hpp"
#include "engine/scripting/DeclarationEvaluator.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/scripting/ScriptDeclarationCache.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/GameObject.hpp"
#include "engine/Logger.hpp"
#include "engine/physics2d/Joint2D.hpp"
#include "engine/network/NetworkClient.hpp"
#include "engine/network/NetworkServer.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/MathSerialization.hpp"
#include "engine/serialization/ComponentSerializer.hpp"
#include "engine/serialization/JsonLimits.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <math/Vector4.hpp>
#include "engine/common/Color.hpp"
#include "engine/scripting/LuaFieldAnnotations.hpp"

namespace N2Engine::Scripting
{
    namespace
    {
        /// LuaBudgetScope where scripts run; nothing where they do not (the scope would make the engine's Lua state just to
        /// count in it). The policy is set once at start-up, so the scope is opened and closed under the same one.
        class EntryScope
        {
            std::optional<LuaBudgetScope> _scope;

        public:
            EntryScope()
            {
                if (LuaRuntime::RunsScripts())
                {
                    _scope.emplace();
                }
            }
        };

        /// Pushes sol's error handler (or nil), the function `name` of a script's table and the table, for a call with
        /// lua_pcall. True when the function was found by plain reads of the table and of the tables its __index names, as
        /// nearly every script's is: those run no script code and make nothing, so they need no protected call and no
        /// registry reference, which cost more than the call itself (issue #604). False leaves the lookup to the caller
        /// (the script's own __index function, no such method, something else than a function): the stack then holds
        /// scraps for the caller to drop. The method is looked up each time, so a script may replace it whenever it likes.
        bool PushPlainMethod(lua_State *L, const sol::table &instance, const std::string_view name)
        {
            constexpr int kLongestChain = 16; // of classes; a longer one goes the other way
            if (lua_checkstack(L, LUA_MINSTACK) == 0)
            {
                return false;
            }
            lua_pushglobaltable(L);
            lua_pushstring(L, sol::detail::default_handler_name()); // kept by the runtime, so found and not made
            lua_rawget(L, -2);
            lua_remove(L, -2);
            instance.push(L);
            lua_pushvalue(L, -1); // handler, instance, and the table to look in
            for (int i = 0; i < kLongestChain; ++i)
            {
                lua_pushlstring(L, name.data(), name.size());
                const int type = lua_rawget(L, -2);
                if (type == LUA_TFUNCTION)
                {
                    lua_replace(L, -2);
                    lua_insert(L, -2);
                    return true;
                }
                if (type != LUA_TNIL || lua_getmetatable(L, -2) == 0)
                {
                    return false;
                }
                lua_pushliteral(L, "__index");
                if (lua_rawget(L, -2) != LUA_TTABLE)
                {
                    return false;
                }
                lua_replace(L, -4); // the next table to look in; the nil and the metatable go
                lua_pop(L, 2);
            }
            return false;
        }

        /// The list of fields is known. That is so for a script that declares them, and for one that declares none (it
        /// returned a table and no SerializableFields table: declared is false and nothing went wrong), as long as no
        /// limit was hit and nothing in the LIST came from the engine. A partial list (an error such as "more fields than
        /// the limit" beside a declared one) is still a list. (A field whose own default is unknown is listed too: that
        /// is a field, not the list.)
        bool IsReadable(const DeclarationResult &declaration)
        {
            return !declaration.unevaluable && !declaration.budgetExceeded && !declaration.memoryExhausted &&
                   (declaration.declared || declaration.errors.empty());
        }

        /// What kind of default a stored value looks like, for a script whose declarations could not be read: as
        /// InjectFieldsIntoScript would hand it to the script
        LuaDefaultKind KindOfStoredValue(const nlohmann::json &value)
        {
            if (value.is_number_float())
                return LuaDefaultKind::Float;
            if (value.is_number_integer())
                return LuaDefaultKind::Integer;
            if (value.is_boolean())
                return LuaDefaultKind::Bool;
            if (value.is_string())
                return LuaDefaultKind::String;
            if (value.is_object() && value.contains("r") && value.contains("g") && value.contains("b"))
                return LuaDefaultKind::Color;
            if (value.is_object() && value.contains("x"))
            {
                if (value.contains("w"))
                    return LuaDefaultKind::Vector4;
                return value.contains("y") && !value.contains("z") ? LuaDefaultKind::Vector2 : LuaDefaultKind::Vector3;
            }
            return LuaDefaultKind::Other;
        }
    }

    namespace
    {
        /// A saved vector or colour as the script's own type, told by its keys. {x, y} is a Vector2 unless the field is
        /// declared a Vector3; any other partial vector is a Vector3. Missing or non-numeric components are 0 (a partial
        /// one used to throw out of scene loading)
        void InjectVectorValue(sol::table &instance, const std::string &key, const nlohmann::json &value,
                               const sol::optional<sol::table> &fieldsTable)
        {
            const auto component = [&value](const char *name)
            {
                return value.contains(name) && value[name].is_number() ? value[name].get<float>() : 0.0f;
            };
            if (value.contains("r") && value.contains("g") && value.contains("b"))
            {
                const float alpha = value.contains("a") ? component("a") : 1.0f;
                instance[key] = Common::Color{component("r"), component("g"), component("b"), alpha};
                return;
            }
            if (!value.contains("x"))
                return;
            bool declaredVector3 = false;
            if (fieldsTable)
            {
                const sol::object definition = fieldsTable->get<sol::object>(key);
                declaredVector3 = definition.is<Math::Vector3>(); // the shorthand
                if (definition.get_type() == sol::type::table)
                {
                    const auto table = definition.as<sol::table>();
                    declaredVector3 = table.get_or<std::string>("type", "") == "Vector3" ||
                                      table.get<sol::object>("default").is<Math::Vector3>();
                }
            }
            if (!declaredVector3 && value.contains("w"))
                instance[key] = Math::Vector4{component("w"), component("x"), component("y"), component("z")};
            else if (!declaredVector3 && value.contains("y") && !value.contains("z"))
                instance[key] = Math::Vector2{component("x"), component("y")};
            else
                instance[key] = Math::Vector3{component("x"), component("y"), component("z")};
        }
    }

    LuaComponent::LuaComponent(GameObject &gameObject)
        : SerializableComponent(gameObject) {}

    LuaComponent::~LuaComponent()
    {
        // Normally OnDestroy already did this; this covers components freed without it
        ReleaseScript();
    }

    void LuaComponent::ReleaseScript()
    {
        *_alive = false;
        UnsubscribeReload();

        // Closures the script registered can outlive this component (they keep `self` alive);
        // make those fields nil so a stray call errors in Lua instead of touching freed memory
        if (_scriptInstance.valid())
        {
            // The destructor calls this: nothing may leave it (GuardedAccess does not throw, but this is the one
            // place where an exception would be std::terminate)
            const std::uint64_t panicsBefore = LuaRuntime::Instance().PanicCount();
            try
            {
                GuardedAccess([this]
                {
                    _scriptInstance["component"] = sol::lua_nil;
                    _scriptInstance["gameObject"] = sol::lua_nil;
                }, 2);
            }
            catch (...)
            {
                LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            }
        }
    }

    void LuaComponent::UnsubscribeReload()
    {
        ScriptDeclarationCache::Instance().Unsubscribe(this);
        // Only an existing runtime has callbacks to remove: asking for it would make a Lua state (and a destructor of a
        // component on a host that runs no scripts must not)
        if (LuaRuntime::HasInstance())
        {
            LuaRuntime::Instance().UnregisterReloadCallbacks(this);
        }
    }

    void LuaComponent::ReportScriptError(const std::string_view what, const std::string_view message)
    {
        if (LuaRuntime::IsLimitError(message))
        {
            if (!_faulted)
            {
                _faulted = true;
                Logger::Error(std::format("Lua {} in {} aborted: {}. The script is switched off until it is set again or reloaded.",
                                          what, _scriptPath.ToString(), message));
            }
            return;
        }
        Logger::Error(std::format("Lua {} error in {}: {}", what, _scriptPath.ToString(), message));
    }

    bool LuaComponent::GuardedAccess(const std::function<void()> &body, const int references)
    {
        // A Lua protected call, so an error in a metamethod (or the budget) is a return value here: never a panic
        // (a C++ exception thrown through Lua's C frames) and never a jump over this function's frames
        std::string error;
        const std::uint64_t panicsBefore = LuaRuntime::Instance().PanicCount();
        try
        {
            // The bodies make sol references (a method read as a function, the fields' tables and values): free registry
            // slots first, so none of them has to grow the registry. Where Lua's errors are C++ exceptions (the web
            // build, MSVC Debug) a failing luaL_ref inside sol's noexcept constructors ends the process even in a
            // protected call; with the slots reserved it cannot fail. A body holds a few references at a time.
            if (LuaRuntime::Instance().ReserveReferences(references, error) && LuaRuntime::Instance().ProtectedCall(body, error))
            {
                return true;
            }
        }
        catch (...)
        {
            // ProtectedCall is not expected to throw (it reads its error without converting it); kept so a Lua
            // failure can never leave a lifecycle call or a destructor
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            error = "unknown error";
        }
        ReportScriptError("access", error);
        return false;
    }

    bool LuaComponent::HasMethod(const char *methodName)
    {
        // No instance exists where scripts do not run; if one was made under another policy it is not asked either: reading
        // a method can run the script's __index
        if (!_scriptInstance.valid() || !LuaRuntime::RunsScripts())
            return false;

        bool has = false;
        GuardedAccess([&] { has = _scriptInstance[methodName].valid(); }, 2);
        return has;
    }

    std::uint32_t LuaComponent::GetProfilerObject()
    {
        if (_profilerSession != Profiling::Session())
        {
            _profilerSession = Profiling::Session();
            _profilerObject = Profiling::RegisterObject(_gameObject.GetUUID().ToString(), _gameObject.GetName());
        }
        return _profilerObject;
    }

    std::uint32_t LuaComponent::GetProfilerName(const char *callback)
    {
        if (!_script)
        {
            return 0;
        }
        // By address: a callback's name is a literal at the place that calls it
        for (const auto &[known, name] : _script->profilerNames)
        {
            if (known == callback)
            {
                return name;
            }
        }
        const Profiling::NameId name = Profiling::RegisterName(Profiling::Category::Script, callback, _scriptPath.ToString());
        _script->profilerNames.emplace_back(callback, name);
        return name;
    }

    template <typename... Args>
    void LuaComponent::CallLuaMethod(const char *methodName, Args &&... args)
    {
        if (_hasMissingScript || _faulted)
            return; // Silently skip if script is missing, or it ran out of budget
        if (!LuaRuntime::RunsScripts())
            return; // DeclarationsOnly: there is no instance and nothing may run (no caller gets here; this is the guard)

        const bool recorded = Profiling::IsRecording();
        const Profiling::Scope profile(recorded ? GetProfilerName(methodName) : 0, recorded ? GetProfilerObject() : 0);

        // One budget for the whole call, whatever it triggers (see LuaBudgetScope); the script's declared
        // InstructionBudget when it is larger and this is the outermost entry
        const LuaBudgetScope budget(_instructionBudget);

        // Callbacks the script registers during this call (e.g. Subscribe in OnAttach) are tied to this
        // component (and to this script instance: see RetireScriptInstance)
        ScriptLifetimeScope scope(_alive);

        const std::uint64_t panicsBefore = LuaRuntime::Instance().PanicCount();
        try
        {
            lua_State *L = _scriptInstance.lua_state();
            const int base = lua_gettop(L);
            if (PushPlainMethod(L, _scriptInstance, methodName))
            {
                const int pushed = sol::stack::multi_push_reference(L, std::forward<Args>(args)...);
                int status = LUA_OK;
                try
                {
                    status = lua_pcall(L, 1 + pushed, 0, lua_isnil(L, base + 1) ? 0 : base + 1);
                }
                catch (const std::exception &e)
                {
                    // Not an error of Lua's: reported as one, as RunSource does
                    lua_pushstring(L, e.what());
                    status = LUA_ERRRUN;
                }
                if (status != LUA_OK)
                {
                    const sol::protected_function_result failed(L, lua_gettop(L), 0, 1, static_cast<sol::call_status>(status));
                    ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError(LuaRuntime::ErrorText(failed),
                                                                                         status == LUA_ERRMEM));
                }
                lua_settop(L, base);
                return;
            }
            lua_settop(L, base);

            // Reading the method can run the script's __index: do it in a protected call
            sol::protected_function func;
            if (!GuardedAccess([&] { func = _scriptInstance[methodName].get<sol::protected_function>(); }, 2))
            {
                return;
            }
            auto result = func(_scriptInstance, std::forward<Args>(args)...);

            if (!result.valid())
            {
                // The budget error from the runtime's state when it is spent (the scope above is still open), a
                // memory error from the call's status, not from an error object that can be displaced, and the text
                // read without converting (ErrorText)
                ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError(
                                                  LuaRuntime::ErrorText(result),
                                                  result.status() == sol::call_status::memory));
            }
        }
        catch (const std::exception &e)
        {
            // Includes the panic path: pushing the arguments happens before sol's protected call, so at the memory
            // cap it fails outside it and sol throws
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError(e.what()));
        }
        catch (...)
        {
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError("unknown error"));
        }
    }

    template <typename MakeArgument>
    void LuaComponent::CallLuaMethodWithArgument(const char *methodName, MakeArgument makeArgument)
    {
        if (_hasMissingScript || _faulted || !LuaRuntime::RunsScripts())
            return;

        // Collision and trigger callbacks run inside the fixed step: Time is the tick clock in a network mode
        const Bindings::SimCallbackScope simScope;

        // The object makeArgument returns is a registry reference made outside a protected call (sol::make_object):
        // free slots first (one is needed, a second is margin for a temporary), so it allocates nothing there (the
        // userdata it wraps still can fail: caught below)
        std::string reserveError;
        if (!LuaRuntime::Instance().ReserveReferences(2, reserveError))
        {
            ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError(reserveError));
            return;
        }
        const std::uint64_t panicsBefore = LuaRuntime::Instance().PanicCount();
        sol::object argument;
        try
        {
            argument = makeArgument();
        }
        catch (const std::exception &e)
        {
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError(e.what()));
            return;
        }
        catch (...)
        {
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            ReportScriptError(methodName, LuaRuntime::Instance().LimitAwareError("unknown error"));
            return;
        }
        CallLuaMethod(methodName, std::move(argument));
    }

    void LuaComponent::SetScript(const IO::ResourcePath &path)
    {
        // A different script keeps only the fields it declares itself (not on the first SetScript, which
        // may follow Deserialize filling _scriptData)
        const EntryScope budget;
        const bool otherScript = _scriptPath.IsValid() && _scriptPath != path;
        _scriptPath = path;
        _script = nullptr;
        _declaration = nullptr;
        _declarationRefused = false;

        // Use ResourceLoader and gracefully handle missing files
        auto scriptAsset = IO::ResourceLoader::Instance().Load<LuaScript>(path);
        if (!scriptAsset)
        {
            Logger::Warn(std::format("Script file not found or failed to load: {}", path.ToString()));
            // The previous script used to stay referenced, and its subscriptions kept firing
            RetireScriptInstance();
            _faulted = false;
            _hasMissingScript = true;
            CacheLifecycleMethods();
            return;
        }

        _script = scriptAsset;
        const std::string moduleName = LuaRuntime::PathToModuleName(path);
        // Register the reload callback, replacing any from a previous SetScript; removed on destroy
        if (!LuaRuntime::RunsScripts())
        {
            UnsubscribeReload();
            LoadDeclaration(false, otherScript);
            ScriptDeclarationCache::Instance().Subscribe(moduleName, [this]() { ReloadScript(); }, this);
            return;
        }
        LoadScriptInstance(false, otherScript);

        UnsubscribeReload();
        LuaRuntime::Instance().RegisterReloadCallback(moduleName, [this]()
        {
            ReloadScript();
        }, this);
    }

    // ---- Network RPCs (netcode stage B7) ----------------------------------------------------------------------------------

    namespace
    {
        [[noreturn]] void RpcDeclarationError(const std::string &script, const std::string &rpc, const std::string &text)
        {
            throw std::runtime_error(std::format("{}: Rpcs.{}: {}", script, rpc, text));
        }

        /// One entry of an `args` list: "float", or { type = "float", min = 0, max = 10 }
        FieldInfo ParseRpcParam(const sol::object &entry, const std::size_t index, const std::string &script,
                                const std::string &rpc)
        {
            std::string type;
            std::optional<double> low;
            std::optional<double> high;
            if (entry.get_type() == sol::type::string)
            {
                type = entry.as<std::string>();
            }
            else if (entry.get_type() == sol::type::table)
            {
                for (const auto &pair : entry.as<sol::table>())
                {
                    if (pair.first.get_type() != sol::type::string)
                    {
                        RpcDeclarationError(script, rpc, std::format("argument {} has a key that is not a name", index));
                    }
                    const std::string key = pair.first.as<std::string>();
                    if (key == "type" && pair.second.get_type() == sol::type::string)
                    {
                        type = pair.second.as<std::string>();
                    }
                    else if (key == "min" && pair.second.get_type() == sol::type::number)
                    {
                        low = pair.second.as<double>();
                    }
                    else if (key == "max" && pair.second.get_type() == sol::type::number)
                    {
                        high = pair.second.as<double>();
                    }
                    else
                    {
                        RpcDeclarationError(script, rpc,
                                            std::format("argument {}: only type (a string), min and max (numbers) are allowed",
                                                        index));
                    }
                }
            }
            else
            {
                RpcDeclarationError(script, rpc, std::format("argument {} must be a type name or a table", index));
            }

            FieldInfo field;
            field.name = "arg" + std::to_string(index);
            field.displayName = field.name;
            field.typeName = type;
            if (type == "bool")
            {
                field.kind = FieldKind::Bool;
            }
            else if (type == "int")
            {
                field.kind = FieldKind::Int;
            }
            else if (type == "float")
            {
                field.kind = FieldKind::Float;
            }
            else if (type == "string")
            {
                field.kind = FieldKind::String;
            }
            else if (type == "Vector3")
            {
                field.kind = FieldKind::Vector3;
            }
            else
            {
                RpcDeclarationError(script, rpc,
                                    std::format("argument {}: type must be bool, int, float, string or Vector3", index));
            }
            if (low.has_value() || high.has_value())
            {
                if (!low.has_value() || !high.has_value() || !(*low < *high) || (field.kind != FieldKind::Int && field.kind != FieldKind::Float))
                {
                    RpcDeclarationError(script, rpc,
                                        std::format("argument {}: min and max go together, min below max, on an int or a float",
                                                    index));
                }
                field.range = std::make_pair(*low, *high);
            }
            return field;
        }

        sol::object RpcArgumentToLua(sol::state &lua, const FieldInfo &field, const nlohmann::json &value)
        {
            switch (field.kind)
            {
            case FieldKind::Bool:
                return sol::make_object(lua, value.get<bool>());
            case FieldKind::Int:
                return sol::make_object(lua, value.get<std::int64_t>());
            case FieldKind::Float:
                return sol::make_object(lua, value.get<double>());
            case FieldKind::String:
                return sol::make_object(lua, value.get<std::string>());
            case FieldKind::Vector3:
                return sol::make_object(lua, value.get<Math::Vector3>());
            default:
                return sol::object();
            }
        }

        nlohmann::json RpcArgumentFromLua(const sol::stack_proxy &value, const FieldInfo &field, const std::size_t index)
        {
            const auto fail = [&](const char *expected)
            {
                throw std::runtime_error(std::format("Rpc argument {} must be {}", index, expected));
            };
            switch (field.kind)
            {
            case FieldKind::Bool:
                if (value.get_type() != sol::type::boolean)
                {
                    fail("a boolean");
                }
                return nlohmann::json(value.get<bool>());
            case FieldKind::Int:
            {
                if (value.get_type() != sol::type::number)
                {
                    fail("a whole number");
                }
                const double number = value.get<double>();
                if (!std::isfinite(number) || number != std::floor(number) || std::fabs(number) > 9.0e15)
                {
                    fail("a whole number");
                }
                return nlohmann::json(static_cast<std::int64_t>(number));
            }
            case FieldKind::Float:
            {
                if (value.get_type() != sol::type::number)
                {
                    fail("a number");
                }
                const double number = value.get<double>();
                if (!std::isfinite(number))
                {
                    fail("a finite number");
                }
                return nlohmann::json(number);
            }
            case FieldKind::String:
                if (value.get_type() != sol::type::string)
                {
                    fail("a string");
                }
                return nlohmann::json(value.get<std::string>());
            case FieldKind::Vector3:
                if (!value.is<Math::Vector3>())
                {
                    fail("a Vector3");
                }
                return nlohmann::json(value.get<Math::Vector3>());
            default:
                fail("a supported type");
            }
            return nlohmann::json();
        }
    }

    void LuaComponent::BuildRpcTable()
    {
        _rpcs.clear();
        _rpcsBuilt = true;
        if (!_scriptInstance.valid() || !LuaRuntime::RunsScripts() || _hasMissingScript)
        {
            return;
        }
        const std::string script = _scriptPath.ToString();
        GuardedAccess([&]
        {
            const sol::optional<sol::table> declared = _scriptInstance["Rpcs"];
            if (!declared)
            {
                return;
            }
            for (const auto &pair : *declared)
            {
                try
                {
                    if (pair.first.get_type() != sol::type::string || pair.second.get_type() != sol::type::table)
                    {
                        throw std::runtime_error(script + ": Rpcs: every entry is a name and a table");
                    }
                    if (_rpcs.size() >= Network::kMaxRpcsPerComponent)
                    {
                        throw std::runtime_error(std::format("{}: Rpcs: at most {} RPCs", script, Network::kMaxRpcsPerComponent));
                    }
                    Network::RpcDescriptor rpc;
                    rpc.name = pair.first.as<std::string>();
                    bool haveTarget = false;
                    for (const auto &field : pair.second.as<sol::table>())
                    {
                        if (field.first.get_type() != sol::type::string)
                        {
                            RpcDeclarationError(script, rpc.name, "has a key that is not a name");
                        }
                        const std::string key = field.first.as<std::string>();
                        if (key == "target" && field.second.get_type() == sol::type::string)
                        {
                            const std::string target = field.second.as<std::string>();
                            haveTarget = true;
                            if (target == "server")
                            {
                                rpc.direction = Network::RpcDirection::ClientToServer;
                            }
                            else if (target == "client")
                            {
                                rpc.direction = Network::RpcDirection::ServerToClient;
                            }
                            else if (target == "owner")
                            {
                                rpc.direction = Network::RpcDirection::ServerToOwner;
                            }
                            else
                            {
                                RpcDeclarationError(script, rpc.name, "target must be \"server\", \"client\" or \"owner\"");
                            }
                        }
                        else if (key == "reliable" && field.second.get_type() == sol::type::boolean)
                        {
                            rpc.reliable = field.second.as<bool>();
                        }
                        else if (key == "cosmetic" && field.second.get_type() == sol::type::boolean)
                        {
                            rpc.cosmetic = field.second.as<bool>();
                        }
                        else if (key == "args" && field.second.get_type() == sol::type::table)
                        {
                            const sol::table list = field.second.as<sol::table>();
                            const std::size_t count = list.size();
                            if (count > Network::kMaxRpcParams)
                            {
                                RpcDeclarationError(script, rpc.name,
                                                    std::format("at most {} arguments", Network::kMaxRpcParams));
                            }
                            for (std::size_t i = 1; i <= count; ++i)
                            {
                                rpc.params.push_back(ParseRpcParam(list.get<sol::object>(i), i, script, rpc.name));
                            }
                        }
                        else
                        {
                            RpcDeclarationError(script, rpc.name,
                                                "only target (a string), reliable and cosmetic (booleans) and args (a list) are allowed");
                        }
                    }
                    if (!haveTarget)
                    {
                        RpcDeclarationError(script, rpc.name, "needs a target");
                    }
                    const std::string problem = Network::ValidateRpcDescriptor(rpc);
                    if (!problem.empty())
                    {
                        RpcDeclarationError(script, rpc.name, problem);
                    }
                    _rpcs.push_back(std::move(rpc));
                }
                catch (const std::exception &e)
                {
                    // The one RPC is left out; the others still declare
                    Logger::Error(e.what());
                }
            }
        }, 4);
        std::sort(_rpcs.begin(), _rpcs.end(),
                  [](const Network::RpcDescriptor &a, const Network::RpcDescriptor &b) { return a.name < b.name; });
        // A duplicate name cannot come out of a table, but keep the list strictly sorted whatever it holds
        _rpcs.erase(std::unique(_rpcs.begin(), _rpcs.end(),
                                [](const Network::RpcDescriptor &a, const Network::RpcDescriptor &b) { return a.name == b.name; }),
                    _rpcs.end());
    }

    const std::vector<Network::RpcDescriptor> *LuaComponent::GetRpcTable()
    {
        if (!_rpcsBuilt)
        {
            BuildRpcTable();
        }
        return _rpcs.empty() ? nullptr : &_rpcs;
    }

    bool LuaComponent::InvokeRpc(const Network::RpcDescriptor &rpc, const Network::RpcContext &context,
                                 const std::vector<nlohmann::json> &args)
    {
        if (_hasMissingScript || _faulted || !LuaRuntime::RunsScripts() || !_scriptInstance.valid())
        {
            return false;
        }
        const std::string method = "OnRpc_" + rpc.name;
        if (!HasMethod(method.c_str()))
        {
            return false;
        }
        if (args.size() != rpc.params.size())
        {
            return false;
        }

        // The argument objects are registry references made outside a protected call: free slots first (as
        // CallLuaMethodWithArgument does), and a failure at the memory cap is reported, not thrown
        std::string reserveError;
        if (!LuaRuntime::Instance().ReserveReferences(static_cast<int>(args.size()) + 2, reserveError))
        {
            ReportScriptError(method, LuaRuntime::Instance().LimitAwareError(reserveError));
            return false;
        }
        const std::uint64_t panicsBefore = LuaRuntime::Instance().PanicCount();
        std::vector<sol::object> objects;
        try
        {
            sol::state &lua = LuaRuntime::Instance().GetState();
            objects.reserve(args.size());
            for (std::size_t i = 0; i < args.size(); ++i)
            {
                objects.push_back(RpcArgumentToLua(lua, rpc.params[i], args[i]));
            }
        }
        catch (const std::exception &e)
        {
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            ReportScriptError(method, LuaRuntime::Instance().LimitAwareError(e.what()));
            return false;
        }
        catch (...)
        {
            LuaRuntime::Instance().RecoverAfterPanic(panicsBefore);
            ReportScriptError(method, LuaRuntime::Instance().LimitAwareError("unknown error"));
            return false;
        }
        // The handler runs in the same budget scope as every other call into the script (CallLuaMethod)
        // An RPC handler is a simulation callback of the network tick: Time is the tick clock in a network mode
        const Bindings::SimCallbackScope simScope;
        // CallLuaMethod's name must stay where it is (GetProfilerName): one text for each name that scripts declared
        static std::set<std::string, std::less<>> names;
        CallLuaMethod(names.insert(method).first->c_str(), static_cast<std::uint32_t>(context.sender), sol::as_args(objects));
        return !_faulted;
    }

    bool LuaComponent::SendRpcFromScript(const std::string &name, const sol::variadic_args &arguments,
                                         const std::optional<Network::ClientId> client)
    {
        const std::vector<Network::RpcDescriptor> *const table = GetRpcTable();
        if (table == nullptr)
        {
            throw std::runtime_error("Rpc: this script declares no Rpcs");
        }
        const auto found = std::find_if(table->begin(), table->end(),
                                        [&](const Network::RpcDescriptor &rpc) { return rpc.name == name; });
        if (found == table->end())
        {
            throw std::runtime_error(std::format("Rpc: this script declares no RPC named '{}'", name));
        }
        if (arguments.size() != found->params.size())
        {
            throw std::runtime_error(
                std::format("Rpc {}: expected {} arguments, got {}", name, found->params.size(), arguments.size()));
        }
        std::vector<nlohmann::json> args;
        args.reserve(arguments.size());
        for (std::size_t i = 0; i < arguments.size(); ++i)
        {
            args.push_back(RpcArgumentFromLua(arguments[i], found->params[i], i + 1));
        }

        Network::RpcSendResult result = Network::RpcSendResult::NoTarget;
#if N2ENGINE_NETWORK_ENABLED
        if (found->direction == Network::RpcDirection::ClientToServer)
        {
            if (Network::NetworkClient *const active = Network::NetworkClient::Active())
            {
                result = active->CallRpc(*this, name, args);
            }
        }
        else if (Network::NetworkServer *const active = Network::NetworkServer::Active())
        {
            const Network::RpcTarget target = found->direction == Network::RpcDirection::ServerToOwner
                                                  ? Network::RpcTarget::Owner
                                                  : (client.has_value() ? Network::RpcTarget::Client : Network::RpcTarget::All);
            result = active->CallRpc(*this, name, args, target, client.value_or(Network::kServerClientId));
        }
#else
        (void)client;
        static bool warned = false;
        if (!warned)
        {
            warned = true;
            Logger::Warn("Rpc: the network module is not in this build (N2ENGINE_USE_NETWORK is OFF): the call is not sent");
        }
#endif
        return result == Network::RpcSendResult::Sent;
    }

    void LuaComponent::ClearScript()
    {
        const EntryScope budget;
        UnsubscribeReload();
        RetireScriptInstance();
        _faulted = false;
        _scriptPath = IO::ResourcePath{};
        _script = nullptr;
        _declaration = nullptr;
        _declarationRefused = false;
        _hasMissingScript = false;
        CacheLifecycleMethods();
    }

    sol::table LuaComponent::CreateScriptInstance()
    {
        if (!_script)
            return sol::table{};

        auto &lua = LuaRuntime::Instance().GetState();

        // The chunk and the instance setup below (assigning into a table whose metatable the script chose can run its
        // __newindex) share one budget
        const LuaBudgetScope budget;
        // At most the chunk's first value stays on the stack (RunChunk), so the copies below, which allocate outside
        // a protected call, cannot leave more on the stack than the panic path's padding covers
        // A failure that is the memory cap's (or the budget's) is logged once per script, whatever the step
        const auto logLoadFailure = [this](const std::string &error)
        {
            if (!LuaRuntime::IsLimitError(error) || LuaRuntime::Instance().ShouldLogLimitError(_scriptPath.ToString()))
            {
                Logger::Error(std::format("Failed to load script {}: {}", _scriptPath.ToString(), error));
            }
        };
        auto result = LuaRuntime::Instance().RunChunk(_script->GetSourceCode(), _scriptPath.ToString());

        if (!result.valid())
        {
            logLoadFailure(LuaRuntime::Instance().LimitAwareError(
                LuaRuntime::ErrorText(result), result.status() == sol::call_status::memory));
            return sol::table{};
        }

        sol::table scriptClass;

        if (result.return_count() > 0 && result[0].is<sol::table>())
        {
            // The reference to the chunk's table is made outside a protected call (a stack value to a registry
            // reference): free registry slots first (one is needed for it, one for the instance table the protected call
            // below makes, and as many again as margin for temporaries), so at the memory cap it allocates nothing
            // (sol's constructors are noexcept: a failure there would end the process)
            std::string reserveError;
            if (!LuaRuntime::Instance().ReserveReferences(4, reserveError))
            {
                logLoadFailure(LuaRuntime::Instance().LimitAwareError(reserveError));
                return sol::table{};
            }
            scriptClass = result[0];
        }
        else
        {
            Logger::Error("Script must return a table");
            return sol::table{};
        }

        // The VM runs a __gc finalizer with its debug hooks off, so the budget could not stop a looping one: the class
        // is read for it (raw, with Lua's own API: no sol reference is made for the value, which is the script's) and
        // the table and the handles are made, all in a protected call: each allocates, and at the memory cap an
        // allocation outside one would go down the panic path. The table and the handles are made so anything that
        // copies them out of self can't reach freed objects later.
        sol::table instance;
        bool definesFinalizer = false;
        const bool bound = GuardedAccess([&]
        {
            lua_State *L = scriptClass.lua_state();
            scriptClass.push(L);
            lua_pushstring(L, "__gc");
            lua_rawget(L, -2);
            const int gcType = lua_type(L, -1);
            lua_pop(L, 2);
            if (gcType != LUA_TNIL && gcType != LUA_TNONE)
            {
                definesFinalizer = true;
                return;
            }
            instance = lua.create_table();
            instance[sol::metatable_key] = scriptClass;
            instance["component"] = ComponentRef<LuaComponent>(*this);
            instance["gameObject"] = GameObjectRef(_gameObject);
            // self:Rpc(name, ...) and self:RpcTo(client, name, ...): the token expires with the component
            const std::weak_ptr<const bool> token = GetLifetimeToken();
            instance["Rpc"] = [this, token](const sol::object &, const std::string &name, const sol::variadic_args arguments) -> bool
            {
                if (token.expired())
                {
                    return false;
                }
                return SendRpcFromScript(name, arguments, std::nullopt);
            };
            instance["RpcTo"] = [this, token](const sol::object &, const double target, const std::string &name,
                                              const sol::variadic_args arguments) -> bool
            {
                if (token.expired())
                {
                    return false;
                }
                if (!(target >= 1.0 && target <= 4294967295.0) || target != std::floor(target))
                {
                    throw std::runtime_error("RpcTo: the first argument is a client id");
                }
                return SendRpcFromScript(name, arguments, static_cast<Network::ClientId>(target));
            };
        });
        if (definesFinalizer)
        {
            Logger::Error(std::format("Script {} defines __gc, which scripts may not use", _scriptPath.ToString()));
            return sol::table{};
        }
        if (!bound)
        {
            return sol::table{};
        }

        return instance;
    }

    void LuaComponent::LoadDeclaration(const bool keepOldOnFailure, const bool keepOnlyDeclaredFields)
    {
        // Evaluated off this thread, in a state of its own that has no engine binding; kept per source hash, so the same
        // text (a scene loaded twice, an undo) is read once. Never null.
        bool refused = false;
        const ScriptDeclarationCache::Declaration declaration =
            ScriptDeclarationCache::Instance().Get(_scriptPath, _script->GetSourceCode(), refused);
        if (refused)
        {
            // Not the script's answer (no worker free, the command's budget spent, shutdown): read again when the
            // component is next described. Said once, not on every retry.
            if (!_declarationRefused)
            {
                Logger::Warn(std::format("The declarations of {} are not read now ({}); they are read again when the "
                                         "component is next described",
                                         _scriptPath.ToString(),
                                         declaration->errors.empty() ? std::string{} : declaration->errors.front()));
            }
            _declarationRefused = true;
            _refusedKeepOld = keepOldOnFailure;
            _refusedKeepOnlyDeclared = keepOnlyDeclaredFields;
            if (keepOldOnFailure && _declaration != nullptr && IsReadable(*_declaration) && !_hasMissingScript)
            {
                return; // a reload: the previous version's declarations stay meanwhile
            }
            // Meanwhile it is shown as a script that cannot be read (the keys of its data, left as they are)
            _declaration = declaration;
            _faulted = false;
            _hasMissingScript = true;
            return;
        }
        _declarationRefused = false;

        if (!IsReadable(*declaration) && keepOldOnFailure && _declaration != nullptr && IsReadable(*_declaration) &&
            !_hasMissingScript)
        {
            Logger::Warn(std::format("Keeping the declarations of the running version of {}", _scriptPath.ToString()));
            return;
        }

        _declaration = declaration;
        _faulted = false;
        // As a script that fails to run is: the editor shows it as one it could not load
        _hasMissingScript = !IsReadable(*_declaration);
        if (!IsReadable(*_declaration))
        {
            // _scriptData is left exactly as it is, and the step that drops what the script does not declare is skipped:
            // there is no list to keep to (the cache's log line says why)
            return;
        }

        if (!_scriptData.is_object())
        {
            _scriptData = nlohmann::json::object();
        }
        // A list that is partial (an error was reported: more fields than the limit, say) cannot say what is NOT declared
        if (keepOnlyDeclaredFields && _declaration->errors.empty())
        {
            // An unrelated script must not inherit another's values or references under the same name unless it declares
            // that field (and then, as a field of the component, it keeps the value)
            nlohmann::json kept = nlohmann::json::object();
            for (auto &[fieldName, value] : _scriptData.items())
            {
                const bool isDeclared = std::ranges::any_of(
                    _declaration->fields, [&fieldName](const DeclaredField &field) { return field.name == fieldName; });
                if (isDeclared)
                {
                    kept[fieldName] = JsonLimits::IterativeCopy(value); // field data can nest deep
                }
            }
            _scriptData = std::move(kept);
        }
        // Fields the script declares but _scriptData lacks get their defaults; saved values are kept
        for (const DeclaredField &field : _declaration->fields)
        {
            if (!_scriptData.contains(field.name) && !field.defaultValue.is_null())
            {
                _scriptData[field.name] = field.defaultValue;
            }
        }
    }

    void LuaComponent::RetryRefusedDeclaration() const
    {
        if (!_declarationRefused || !_script || LuaRuntime::RunsScripts())
        {
            return;
        }
        // Components live in their scene's objects, never as const objects: this changes only what the refused reading
        // left undone (the declaration, the missing-script flag, the defaults it adds to _scriptData)
        auto *self = const_cast<LuaComponent *>(this);
        self->LoadDeclaration(_refusedKeepOld, _refusedKeepOnlyDeclared);
    }

    void LuaComponent::AppendDeclaredFields(std::vector<FieldInfo> &fields) const
    {
        if (_declaration == nullptr)
        {
            return;
        }
        if (IsReadable(*_declaration))
        {
            // The same mapping as a running instance's (MakeLuaFieldInfo), sorted by name
            std::vector<FieldInfo> declared = _declaration->ToFieldInfos();
            // What the script's ---@field comments add. Only here, where a host that edits describes a script it does not
            // run: a running game's fields (and what it replicates) come from the declaration alone
            if (_script)
                ApplyLuaFieldAnnotations(declared, *_declaration, _script->GetSourceCode());
            fields.insert(fields.end(), std::make_move_iterator(declared.begin()), std::make_move_iterator(declared.end()));
            return;
        }
        // The script could not be read: nothing is lost or hidden. Every key of the data is a field, of the kind its value
        // has (an object's keys come out sorted).
        if (_scriptData.is_object())
        {
            for (const auto &[fieldName, value] : _scriptData.items())
            {
                fields.push_back(MakeLuaFieldInfo(fieldName, std::string{}, KindOfStoredValue(value)));
            }
        }
    }

    void LuaComponent::LoadScriptInstance(const bool keepOldOnFailure, const bool keepOnlyDeclaredFields)
    {
        // The chunk, the setup that follows it and the OnAttach of a replaced instance share one budget
        const LuaBudgetScope budget;
        sol::table instance = CreateScriptInstance();
        if (!instance.valid() && keepOldOnFailure && _scriptInstance.valid() && !_hasMissingScript)
        {
            Logger::Warn(std::format("Keeping the running version of {}", _scriptPath.ToString()));
            return;
        }

        const sol::table previous = RetireScriptInstance();
        _faulted = false; // a new instance (or none) replaces the one that ran out of budget
        if (!instance.valid())
        {
            _hasMissingScript = true;
            CacheLifecycleMethods();
            return;
        }

        // Moved, not copied: a copy is a registry reference made outside a protected call (see ReserveReferences)
        _scriptInstance = std::move(instance);
        _hasMissingScript = false;
        // The script's metamethods can run in every step below, outside a protected call
        const bool setUp = GuardedAccess([&]
        {
            if (keepOnlyDeclaredFields)
            {
                // An unrelated script must not inherit another's values or references under the same name
                // unless it declares that field (and then, as a field of the component, it keeps the value)
                const sol::optional<sol::table> declared = _scriptInstance["SerializableFields"];
                nlohmann::json kept = nlohmann::json::object();
                if (declared && _scriptData.is_object())
                {
                    for (auto &[fieldName, value] : _scriptData.items())
                    {
                        if (declared->get<sol::object>(fieldName).valid())
                        {
                            kept[fieldName] = JsonLimits::IterativeCopy(value); // field data can nest deep
                        }
                    }
                }
                _scriptData = std::move(kept);
            }
            // Fields the script declares but _scriptData lacks get their defaults; saved values are kept
            ExtractSerializableFields();
            InjectFieldsIntoScript();
            CopyReferenceFields(previous);
        });
        if (!setUp)
        {
            _faulted = true; // half set up: no lifecycle calls until it is set again or reloaded
        }
        CacheLifecycleMethods();

        // Already attached: the first OnAttach won't come again, so the new instance gets its own
        if (_attached && HasMethod("OnAttach"))
        {
            CallLuaMethod("OnAttach");
        }
    }

    sol::table LuaComponent::RetireScriptInstance()
    {
        if (!_scriptInstance.valid())
        {
            return sol::table{};
        }

        const LuaBudgetScope budget;
        // The same teardown a removed component's script gets, so it can undo what OnAttach set up
        if (_attached && !_hasMissingScript && !_faulted)
        {
            if (IsActive() && HasMethod("OnDisable"))
            {
                CallLuaMethod("OnDisable");
            }
            if (HasMethod("OnDestroy"))
            {
                CallLuaMethod("OnDestroy");
            }
        }

        // Its subscriptions stop firing; the next instance's get a flag of their own
        *_alive = false;
        _alive = std::make_shared<bool>(true);
        _rpcsBuilt = false;
        _rpcs.clear();
        GuardedAccess([&]
        {
            _scriptInstance["component"] = sol::lua_nil;
            _scriptInstance["gameObject"] = sol::lua_nil;
        }, 2);
        // The instance leaves the component by a move: a copy would be a registry reference made outside a protected
        // call (see ReserveReferences), and the member is empty afterwards, as `= sol::lua_nil` left it
        return std::move(_scriptInstance);
    }

    void LuaComponent::CopyReferenceFields(const sol::table &from)
    {
        if (!from.valid() || !_scriptInstance.valid())
            return;

        GuardedAccess([&]
        {
        for (auto &[fieldName, value] : _scriptData.items())
        {
            if (value.is_object() && value.contains("$ref"))
            {
                _scriptInstance[fieldName] = from.get<sol::object>(fieldName);
            }
        }
        });
    }

    void LuaComponent::ExtractSerializableFields()
    {
        if (!_scriptInstance.valid())
            return;

        GuardedAccess([&]
        {
        sol::optional<sol::table> fieldsTable = _scriptInstance["SerializableFields"];
        if (!fieldsTable)
            return;

        for (const auto &[key, value] : *fieldsTable)
        {
            // A field is named by a string; any other key (a positional entry) would make sol panic in as<>
            if (key.get_type() != sol::type::string)
                continue;
            std::string fieldName = key.as<std::string>();

            // A Prefab field has no default (nil until one is chosen): `default` is ignored
            if (!_scriptData.contains(fieldName) && !IsPrefabDeclaration(value))
            {
                // Either { default = 5, ... } or the shorthand `speed = 5`. Casting the shorthand to a
                // table used to abort the process (sol has no safety checks enabled here).
                const sol::object defaultVal = value.is<sol::table>()
                                                   ? value.as<sol::table>().get<sol::object>("default")
                                                   : value;

                if (defaultVal.get_type() == sol::type::number)
                {
                    // Keep integers integral (they used to be stored as floats: 3 became 3.0)
                    lua_State *L = defaultVal.lua_state();
                    defaultVal.push(L);
                    const bool isInteger = lua_isinteger(L, -1);
                    lua_pop(L, 1);
                    if (isInteger)
                        _scriptData[fieldName] = defaultVal.as<std::int64_t>();
                    else
                        _scriptData[fieldName] = defaultVal.as<double>();
                }
                else if (defaultVal.is<bool>())
                    _scriptData[fieldName] = defaultVal.as<bool>();
                else if (defaultVal.is<std::string>())
                    _scriptData[fieldName] = defaultVal.as<std::string>();
                // A Color is a Vector4 to sol (its base), so it is asked about first
                else if (defaultVal.is<Common::Color>())
                    _scriptData[fieldName] = nlohmann::json(defaultVal.as<Common::Color &>());
                else if (defaultVal.is<Math::Vector4>())
                    _scriptData[fieldName] = nlohmann::json(defaultVal.as<Math::Vector4 &>());
                else if (defaultVal.is<Math::Vector3>())
                {
                    auto vec = defaultVal.as<Math::Vector3>();
                    _scriptData[fieldName] = {{"x", vec.x}, {"y", vec.y}, {"z", vec.z}};
                }
                else if (defaultVal.is<Math::Vector2>())
                    _scriptData[fieldName] = nlohmann::json(defaultVal.as<Math::Vector2 &>());
            }
        }
        });
    }

    bool LuaComponent::IsPrefabDeclaration(const sol::object &definition)
    {
        // Only a definition table can say `type = "Prefab"` (the shorthand `speed = 5` has no type)
        return definition.get_type() == sol::type::table &&
               definition.as<sol::table>().get_or<std::string>("type", "") == PrefabFieldType;
    }

    void LuaComponent::InjectPrefabField(const std::string &key, const nlohmann::json &value)
    {
        // The asset's UUID as a plain string, never a "$ref" and never through a ReferenceResolver: the handle holds the
        // UUID only and loads nothing until Instantiate. Empty (or anything else) is nil.
        if (value.is_string() && !value.get_ref<const std::string &>().empty())
        {
            const std::string &text = value.get_ref<const std::string &>();
            if (const auto uuid = text.size() == 36 ? Math::UUID::FromString(text) : std::nullopt)
            {
                _scriptInstance[key] = PrefabHandle(*uuid);
                return;
            }
            // Kept as written (a hand edit is not lost), read as nil
            Logger::Warn(std::format("Field '{}' of {}: '{}' is not a prefab UUID; the field reads as nil", key,
                                     _scriptPath.ToString(), text.substr(0, 64)));
        }
        _scriptInstance[key] = sol::lua_nil;
    }

    void LuaComponent::InjectFieldsIntoScript()
    {
        if (!_scriptInstance.valid())
            return;

        GuardedAccess([&]
        {
        const sol::optional<sol::table> fieldsTable = _scriptInstance["SerializableFields"];
        for (auto &[key, value] : _scriptData.items())
        {
            if (fieldsTable && IsPrefabDeclaration(fieldsTable->get<sol::object>(key)))
                InjectPrefabField(key, value);
            else if (value.is_number_float())
                _scriptInstance[key] = value.get<float>();
            else if (value.is_number_integer())
                _scriptInstance[key] = value.get<std::int64_t>();
            else if (value.is_boolean())
                _scriptInstance[key] = value.get<bool>();
            else if (value.is_string())
                _scriptInstance[key] = value.get<std::string>();
            else if (value.is_object())
                InjectVectorValue(_scriptInstance, key, value, fieldsTable);
        }
        });
    }

    void LuaComponent::CacheLifecycleMethods()
    {
        if (!_scriptInstance.valid())
        {
            // Reset all flags if script is invalid
            _hasOnUpdate = false;
            _hasOnFixedUpdate = false;
            _hasOnLateUpdate = false;
            _hasOnCollisionEnter = false;
            _hasOnCollisionStay = false;
            _hasOnCollisionExit = false;
            _hasOnTriggerEnter = false;
            _hasOnTriggerStay = false;
            _hasOnTriggerExit = false;
            _hasOnCollisionEnter2D = false;
            _hasOnCollisionStay2D = false;
            _hasOnCollisionExit2D = false;
            _hasOnTriggerEnter2D = false;
            _hasOnTriggerStay2D = false;
            _hasOnTriggerExit2D = false;
            _hasOnJointBreak2D = false;
            _hasOnAnimationEvent = false;
            _hasOnApplicationQuit = false;
            _hasOnApplicationFocus = false;
            _hasOnSafeAreaChanged = false;
            _hasOnMouseEnter = false;
            _hasOnMouseOver = false;
            _hasOnMouseExit = false;
            _hasOnMouseDown = false;
            _hasOnMouseDrag = false;
            _hasOnMouseUp = false;
            _hasOnMouseUpAsButton = false;
            _hasOnSelect = false;
            _hasOnDeselect = false;
            _hasOnSubmit = false;
            _hasOnCancel = false;
            _instructionBudget = 0;
            return;
        }

        _hasOnUpdate = HasMethod("OnUpdate");
        _hasOnFixedUpdate = HasMethod("OnFixedUpdate");
        _hasOnLateUpdate = HasMethod("OnLateUpdate");
        _hasOnCollisionEnter = HasMethod("OnCollisionEnter");
        _hasOnCollisionStay = HasMethod("OnCollisionStay");
        _hasOnCollisionExit = HasMethod("OnCollisionExit");
        _hasOnTriggerEnter = HasMethod("OnTriggerEnter");
        _hasOnTriggerStay = HasMethod("OnTriggerStay");
        _hasOnTriggerExit = HasMethod("OnTriggerExit");
        _hasOnCollisionEnter2D = HasMethod("OnCollisionEnter2D");
        _hasOnCollisionStay2D = HasMethod("OnCollisionStay2D");
        _hasOnCollisionExit2D = HasMethod("OnCollisionExit2D");
        _hasOnTriggerEnter2D = HasMethod("OnTriggerEnter2D");
        _hasOnTriggerStay2D = HasMethod("OnTriggerStay2D");
        _hasOnTriggerExit2D = HasMethod("OnTriggerExit2D");
        _hasOnJointBreak2D = HasMethod("OnJointBreak2D");
        _hasOnAnimationEvent = HasMethod("OnAnimationEvent");
        _hasOnApplicationQuit = HasMethod("OnApplicationQuit");
        _hasOnApplicationFocus = HasMethod("OnApplicationFocus");
        _hasOnSafeAreaChanged = HasMethod("OnSafeAreaChanged");
        _hasOnMouseEnter = HasMethod("OnMouseEnter");
        _hasOnMouseOver = HasMethod("OnMouseOver");
        _hasOnMouseExit = HasMethod("OnMouseExit");
        _hasOnMouseDown = HasMethod("OnMouseDown");
        _hasOnMouseDrag = HasMethod("OnMouseDrag");
        _hasOnMouseUp = HasMethod("OnMouseUp");
        _hasOnMouseUpAsButton = HasMethod("OnMouseUpAsButton");
        _hasOnSelect = HasMethod("OnSelect");
        _hasOnDeselect = HasMethod("OnDeselect");
        _hasOnSubmit = HasMethod("OnSubmit");
        _hasOnCancel = HasMethod("OnCancel");
        ReadInstructionBudget();
    }

    void LuaComponent::ReadInstructionBudget()
    {
        _instructionBudget = 0;
        if (!_scriptInstance.valid() || !LuaRuntime::RunsScripts())
        {
            return;
        }
        // Read as plain data inside the protected call (a class's __index can run there); judged outside it
        int type = LUA_TNIL;
        double declared = 0.0;
        GuardedAccess([&]
        {
            const sol::object value = _scriptInstance["InstructionBudget"];
            type = static_cast<int>(value.get_type());
            if (type == LUA_TNUMBER)
            {
                declared = value.as<double>();
            }
        }, 2);
        if (type == LUA_TNIL || type == LUA_TNONE)
        {
            return;
        }
        if (type != LUA_TNUMBER || !std::isfinite(declared) || declared < 1.0)
        {
            Logger::Warn(std::format("{}: InstructionBudget must be a positive number of instructions; it is ignored and "
                                     "the default budget applies", _scriptPath.ToString()));
            return;
        }
        if (declared > static_cast<double>(MaxScriptInstructionBudget))
        {
            Logger::Warn(std::format("{}: InstructionBudget {} is more than the most a script may declare; {} is used",
                                     _scriptPath.ToString(), declared, MaxScriptInstructionBudget));
            _instructionBudget = MaxScriptInstructionBudget;
            return;
        }
        _instructionBudget = static_cast<std::uint64_t>(declared);
    }

    void LuaComponent::OnAttach()
    {
        _attached = true; // from now on a replaced script instance is torn down and the new one attached

        if (_hasMissingScript)
        {
            Logger::Warn(std::format("LuaComponent on '{}' has missing script: {}",
                                     _gameObject.GetName(),
                                     _scriptPath.ToString()));
            return;
        }

        if (HasMethod("OnAttach"))
        {
            CallLuaMethod("OnAttach");
        }
    }

    void LuaComponent::OnUpdate()
    {
        if (_hasOnUpdate && !_hasMissingScript)
        {
            CallLuaMethod("OnUpdate");
        }
    }

    void LuaComponent::OnFixedUpdate()
    {
        if (_hasOnFixedUpdate && !_hasMissingScript)
        {
            const Bindings::SimCallbackScope simScope;
            CallLuaMethod("OnFixedUpdate");
        }
    }

    void LuaComponent::OnLateUpdate()
    {
        if (_hasOnLateUpdate && !_hasMissingScript)
        {
            CallLuaMethod("OnLateUpdate");
        }
    }

    void LuaComponent::OnDestroy()
    {
        if (!_hasMissingScript && !_faulted && HasMethod("OnDestroy"))
        {
            CallLuaMethod("OnDestroy");
        }
        ReleaseScript();
    }

    void LuaComponent::OnEnable()
    {
        if (!_hasMissingScript && !_faulted && HasMethod("OnEnable"))
        {
            CallLuaMethod("OnEnable");
        }
    }

    void LuaComponent::OnDisable()
    {
        if (!_hasMissingScript && !_faulted && HasMethod("OnDisable"))
        {
            CallLuaMethod("OnDisable");
        }
    }

    void LuaComponent::OnApplicationQuit()
    {
        if (_hasOnApplicationQuit && !_hasMissingScript)
        {
            CallLuaMethod("OnApplicationQuit");
        }
    }

    void LuaComponent::OnApplicationFocus(const bool focused)
    {
        if (_hasOnApplicationFocus && !_hasMissingScript)
        {
            CallLuaMethod("OnApplicationFocus", focused);
        }
    }

    void LuaComponent::OnSafeAreaChanged(const int left, const int top, const int right, const int bottom)
    {
        if (_hasOnSafeAreaChanged && !_hasMissingScript)
        {
            CallLuaMethod("OnSafeAreaChanged", left, top, right, bottom);
        }
    }

    // Scripts get the collision with handles in place of its raw pointers, so keeping it is safe
    void LuaComponent::OnCollisionEnter(const Physics::Collision &collision)
    {
        if (_hasOnCollisionEnter && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnCollisionEnter", [&] { return Bindings::CollisionToLua(collision, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnCollisionStay(const Physics::Collision &collision)
    {
        if (_hasOnCollisionStay && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnCollisionStay", [&] { return Bindings::CollisionToLua(collision, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnCollisionExit(const Physics::Collision &collision)
    {
        if (_hasOnCollisionExit && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnCollisionExit", [&] { return Bindings::CollisionToLua(collision, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnTriggerEnter(Physics::Trigger trigger)
    {
        if (_hasOnTriggerEnter && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnTriggerEnter", [&] { return Bindings::TriggerToLua(trigger, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnTriggerStay(Physics::Trigger trigger)
    {
        if (_hasOnTriggerStay && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnTriggerStay", [&] { return Bindings::TriggerToLua(trigger, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnTriggerExit(Physics::Trigger trigger)
    {
        if (_hasOnTriggerExit && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnTriggerExit", [&] { return Bindings::TriggerToLua(trigger, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnCollisionEnter2D(const Physics2D::Collision2D &collision)
    {
        if (_hasOnCollisionEnter2D && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnCollisionEnter2D", [&] { return Bindings::Collision2DToLua(collision, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnCollisionStay2D(const Physics2D::Collision2D &collision)
    {
        if (_hasOnCollisionStay2D && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnCollisionStay2D", [&] { return Bindings::Collision2DToLua(collision, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnCollisionExit2D(const Physics2D::Collision2D &collision)
    {
        if (_hasOnCollisionExit2D && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnCollisionExit2D", [&] { return Bindings::Collision2DToLua(collision, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnTriggerEnter2D(const Physics2D::Trigger2D &trigger)
    {
        if (_hasOnTriggerEnter2D && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnTriggerEnter2D", [&] { return Bindings::Trigger2DToLua(trigger, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnTriggerStay2D(const Physics2D::Trigger2D &trigger)
    {
        if (_hasOnTriggerStay2D && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnTriggerStay2D", [&] { return Bindings::Trigger2DToLua(trigger, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnTriggerExit2D(const Physics2D::Trigger2D &trigger)
    {
        if (_hasOnTriggerExit2D && !_hasMissingScript)
        {
            CallLuaMethodWithArgument("OnTriggerExit2D", [&] { return Bindings::Trigger2DToLua(trigger, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnJointBreak2D(Physics2D::Joint2D &joint)
    {
        if (_hasOnJointBreak2D && !_hasMissingScript)
        {
            // The joint component as its checked handle
            CallLuaMethodWithArgument("OnJointBreak2D", [&] { return Bindings::ComponentToLua(joint, _scriptInstance.lua_state()); });
        }
    }

    void LuaComponent::OnAnimationEvent(const std::string &event)
    {
        if (_hasOnAnimationEvent && !_hasMissingScript)
        {
            // One of a simulated Animator comes in the fixed step: Time is the tick clock in a network mode
            const auto *const animator = GetGameObject().GetComponent<Animation::Animator>();
            std::optional<Bindings::SimCallbackScope> simScope;
            if (animator != nullptr && animator->IsSimulated())
            {
                simScope.emplace();
            }
            CallLuaMethod("OnAnimationEvent", event);
        }
    }

    // Pointer events carry no argument; scripts read Input.GetMousePosition if they need the cursor
    void LuaComponent::OnMouseEnter()
    {
        if (_hasOnMouseEnter && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseEnter");
        }
    }

    void LuaComponent::OnMouseOver()
    {
        if (_hasOnMouseOver && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseOver");
        }
    }

    void LuaComponent::OnMouseExit()
    {
        if (_hasOnMouseExit && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseExit");
        }
    }

    void LuaComponent::OnMouseDown()
    {
        if (_hasOnMouseDown && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseDown");
        }
    }

    void LuaComponent::OnMouseDrag()
    {
        if (_hasOnMouseDrag && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseDrag");
        }
    }

    void LuaComponent::OnMouseUp()
    {
        if (_hasOnMouseUp && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseUp");
        }
    }

    void LuaComponent::OnMouseUpAsButton()
    {
        if (_hasOnMouseUpAsButton && !_hasMissingScript)
        {
            CallLuaMethod("OnMouseUpAsButton");
        }
    }

    void LuaComponent::OnSelect()
    {
        if (_hasOnSelect && !_hasMissingScript)
        {
            CallLuaMethod("OnSelect");
        }
    }

    void LuaComponent::OnDeselect()
    {
        if (_hasOnDeselect && !_hasMissingScript)
        {
            CallLuaMethod("OnDeselect");
        }
    }

    void LuaComponent::OnSubmit()
    {
        if (_hasOnSubmit && !_hasMissingScript)
        {
            CallLuaMethod("OnSubmit");
        }
    }

    void LuaComponent::OnCancel()
    {
        if (_hasOnCancel && !_hasMissingScript)
        {
            CallLuaMethod("OnCancel");
        }
    }

    nlohmann::json LuaComponent::Serialize() const
    {
        auto j = SerializableComponent::Serialize();

        // Store script as UUID (preferred) with path fallback
        auto &loader = IO::ResourceLoader::Instance();
        Math::UUID scriptUUID = loader.GetUUID(_scriptPath);

        if (scriptUUID != Math::UUID::ZERO)
        {
            j["scriptUUID"] = scriptUUID.ToString();
        }
        else
        {
            j["scriptPath"] = _scriptPath;
        }

        // Copied without recursion: a script's data is scene data, which can nest up to JsonLimits::MaxSceneJsonDepth
        j["scriptData"] = JsonLimits::IterativeCopy(_scriptData);
        return j;
    }

    void LuaComponent::Deserialize(const nlohmann::json &j, ReferenceResolver *resolver)
    {
        SerializableComponent::Deserialize(j, resolver);

        const EntryScope budget; // SetScript and what follows it each open one; this keeps them in the one entry
        if (j.contains("scriptData") && !j["scriptData"].is_null())
        {
            _scriptData = JsonLimits::IterativeCopy(j["scriptData"]); // as deep as the scene allows
        }

        // Try UUID first (preferred)
        if (j.contains("scriptUUID"))
        {
            auto uuid = Math::UUID::FromString(j["scriptUUID"].get<std::string>());
            if (uuid.has_value())
            {
                // Resolve UUID to path
                auto *meta = IO::ResourceLoader::Instance().GetMetadata(uuid.value());
                if (meta)
                {
                    SetScript(meta->resourcePath);
                }
                else
                {
                    Logger::Warn(std::format("Script UUID not found: {}", uuid.value().ToString()));
                    _hasMissingScript = true;
                }
            }
        }
        // Fallback to path (for backward compatibility)
        else if (j.contains("scriptPath"))
        {
            IO::ResourcePath path = j["scriptPath"].get<IO::ResourcePath>();
            if (path.IsValid())
            {
                SetScript(path);
            }
            else if (_scriptPath.IsValid() || _hasMissingScript)
            {
                // Saved with no script (a new component's scriptPath is empty): a script it has since been given goes
                ClearScript();
            }
        }

        // Resolve references if resolver provided
        if (resolver)
        {
            // Not a copy of j: ResolveReferences reads _scriptData, and copying j would recurse once per JSON level
            resolver->AddPendingReference([this, resolver]()
            {
                ResolveReferences(_scriptData, resolver);
            });
        }
    }

    void LuaComponent::ResolveReferences(const nlohmann::json &j, ReferenceResolver *resolver)
    {
        if (!_scriptInstance.valid())
            return;

        GuardedAccess([&]
        {
        sol::optional<sol::table> fieldsTable = _scriptInstance["SerializableFields"];
        if (!fieldsTable)
            return;

        _hasUnresolvedReferences = false;

        for (auto &[fieldName, value] : _scriptData.items())
        {
            // Check if this is a reference field
            if (value.is_object() && value.contains("$ref"))
            {
                const auto &refValue = value["$ref"];
                if (refValue.is_null())
                {
                    _scriptInstance[fieldName] = sol::lua_nil;
                    continue;
                }

                std::string uuidStr = refValue.get<std::string>();
                auto uuid = Math::UUID::FromString(uuidStr);

                if (!uuid.has_value())
                {
                    Logger::Error(std::format("Invalid UUID in reference field '{}': {}",
                                              fieldName, uuidStr));
                    continue;
                }

                // Get field type from Lua (a shorthand field has no table, so no type)
                const sol::object fieldDefObject = (*fieldsTable)[fieldName];
                const std::string fieldType = fieldDefObject.is<sol::table>()
                                                  ? fieldDefObject.as<sol::table>().get_or<std::string>("type", "")
                                                  : std::string{};

                // Resolve based on type
                if (fieldType == "GameObject")
                {
                    GameObject *go = resolver->FindGameObject(uuid.value());
                    if (go)
                    {
                        _scriptInstance[fieldName] = GameObjectRef(*go);
                    }
                    else
                    {
                        _scriptInstance[fieldName] = sol::lua_nil;
                        _hasUnresolvedReferences = true;
                        Logger::Warn(std::format("Failed to resolve GameObject reference for field '{}'", fieldName));
                    }
                }
                else if (IsComponentType(fieldType))
                {
                    Component *comp = resolver->FindComponent(uuid.value());
                    if (comp)
                    {
                        // As its concrete Lua type (Rigidbody, BoxCollider, ...), not the Component base
                        _scriptInstance[fieldName] = Bindings::ComponentToLua(*comp, _scriptInstance.lua_state());
                    }
                    else
                    {
                        _scriptInstance[fieldName] = sol::lua_nil;
                        _hasUnresolvedReferences = true;
                        Logger::Warn(std::format("Failed to resolve Component reference for field '{}'", fieldName));
                    }
                }
            }
        }
        });
    }

    bool LuaComponent::IsComponentType(const std::string &type) const
    {
        return IsLuaComponentType(type);
    }

    std::vector<FieldInfo> LuaComponent::DescribeFields() const
    {
        std::vector<FieldInfo> fields;

        FieldInfo script;
        script.name = "scriptUUID";
        script.displayName = "Script";
        script.kind = FieldKind::AssetRef;
        script.typeName = std::string(LuaScript::ResourceTypeName);
        script.assetType = script.typeName;
        fields.push_back(std::move(script));

        if (!LuaRuntime::RunsScripts())
        {
            RetryRefusedDeclaration();
            AppendDeclaredFields(fields);
            return fields;
        }
        if (!_scriptInstance.valid())
        {
            return fields;
        }
        const LuaBudgetScope budget;
        // Reading a field of the script's tables can run its metamethods: each read is a Lua protected call
        const auto guarded = [this](const std::function<void()> &body)
        {
            std::string error;
            if (LuaRuntime::Instance().ProtectedCall(body, error))
            {
                return true;
            }
            Logger::Warn(std::format("Lua error reading the fields of {}: {}", _scriptPath.ToString(), error));
            return false;
        };
        // The declarations are read with Lua's own API into plain C++ data: a sol reference made for each key, value or
        // table would be a registry reference (luaL_ref), and where Lua's errors are C++ exceptions (the web build, MSVC
        // Debug) one that fails at the memory cap ends the process even inside a protected call, as outside one. The
        // instance is pushed on the stack, which keeps it alive while the reads run its metamethods (a SetScript from
        // one of them cannot free it).
        using DefaultKind = LuaDefaultKind;
        struct Declaration
        {
            std::string name;
            bool isDefinition = false; // { default = 5, type = "..." } rather than the shorthand `speed = 5`
            std::string declaredType;
            DefaultKind defaultKind = DefaultKind::Other; // what the default (or the shorthand value) is
            // `replicated` of a definition: 0 absent or false, 1 true, 2 present but not a boolean
            int replicated = 0;
        };
        const auto classify = [](lua_State *state, const int index)
        {
            switch (lua_type(state, index))
            {
            case LUA_TNUMBER:
                return lua_isinteger(state, index) != 0 ? DefaultKind::Integer : DefaultKind::Float;
            case LUA_TBOOLEAN:
                return DefaultKind::Bool;
            case LUA_TSTRING:
                return DefaultKind::String;
            default:
            {
                const sol::stack_object object(state, index);
                if (object.is<Common::Color>())
                    return DefaultKind::Color;
                if (object.is<Math::Vector4>())
                    return DefaultKind::Vector4;
                if (object.is<Math::Vector3>())
                    return DefaultKind::Vector3;
                return object.is<Math::Vector2>() ? DefaultKind::Vector2 : DefaultKind::Other;
            }
            }
        };

        // The state is read once, before any script code runs: a metamethod can retire the instance (SetScript), which
        // empties the member and nulls its state
        lua_State *const luaState = _scriptInstance.lua_state();
        std::vector<Declaration> declarations;
        bool declared = false;
        if (!guarded([&]
        {
            lua_State *state = luaState;
            const int base = lua_gettop(state);
            _scriptInstance.push(state);
            lua_getfield(state, -1, "SerializableFields");
            if (lua_type(state, -1) == LUA_TTABLE)
            {
                declared = true;
                const int table = lua_gettop(state);
                lua_pushnil(state);
                while (lua_next(state, table) != 0)
                {
                    // A field is named by a string (a table can be keyed by anything: the script's own business)
                    if (lua_type(state, -2) == LUA_TSTRING)
                    {
                        Declaration declaration;
                        std::size_t length = 0;
                        const char *text = lua_tolstring(state, -2, &length);
                        declaration.name.assign(text, length);
                        // As ExtractSerializableFields reads it: sol's table check accepts a userdata too
                        declaration.isDefinition = lua_type(state, -1) == LUA_TTABLE || lua_type(state, -1) == LUA_TUSERDATA;
                        if (!declaration.isDefinition)
                        {
                            declaration.defaultKind = classify(state, -1);
                        }
                        declarations.push_back(std::move(declaration));
                    }
                    lua_pop(state, 1);
                }
            }
            lua_settop(state, base);
        }) || !declared)
        {
            return fields;
        }

        // A definition's type and default are read one definition at a time, each in a protected call of its own (they
        // can run the definition's metamethods): one that fails leaves that field to its default, the others unaffected
        for (Declaration &declaration : declarations)
        {
            if (!declaration.isDefinition)
            {
                continue;
            }
            guarded([&]
            {
                // An earlier definition's metamethod may have retired the instance: nothing left to read
                if (!_scriptInstance.valid())
                {
                    return;
                }
                lua_State *state = luaState;
                const int base = lua_gettop(state);
                _scriptInstance.push(state);
                lua_getfield(state, -1, "SerializableFields");
                if (lua_type(state, -1) == LUA_TTABLE)
                {
                    lua_pushlstring(state, declaration.name.data(), declaration.name.size());
                    lua_rawget(state, -2);
                    if (lua_type(state, -1) == LUA_TTABLE || lua_type(state, -1) == LUA_TUSERDATA)
                    {
                        const int definition = lua_gettop(state);
                        lua_getfield(state, definition, "type");
                        if (lua_type(state, -1) == LUA_TSTRING)
                        {
                            std::size_t length = 0;
                            const char *text = lua_tolstring(state, -1, &length);
                            declaration.declaredType.assign(text, length);
                        }
                        lua_pop(state, 1);
                        lua_getfield(state, definition, "replicated");
                        if (lua_type(state, -1) == LUA_TBOOLEAN)
                        {
                            declaration.replicated = lua_toboolean(state, -1) != 0 ? 1 : 0;
                        }
                        else if (lua_type(state, -1) != LUA_TNIL)
                        {
                            declaration.replicated = 2;
                        }
                        lua_pop(state, 1);
                        lua_getfield(state, definition, "default");
                        declaration.defaultKind = classify(state, -1);
                    }
                }
                lua_settop(state, base);
            });
        }

        std::vector<FieldInfo> scriptFields;
        for (const Declaration &declaration : declarations)
        {
            // The mapping from a declaration to the editor field is shared with the DeclarationEvaluator
            FieldInfo info = MakeLuaFieldInfo(declaration.name, declaration.declaredType, declaration.defaultKind,
                                              declaration.replicated == 1);
            if (!_replicatedWarned && (declaration.replicated == 2 || (declaration.replicated == 1 && !info.replicated)))
            {
                _replicatedWarned = true;
                Logger::Warn(std::format("Field '{}' of {}: `replicated` must be true or false, and only a bool, int, "
                                         "float, string or Vector3 field can be replicated: it stays local",
                                         declaration.name, _scriptPath.ToString()));
            }
            scriptFields.push_back(std::move(info));
        }

        // A Lua table's order isn't the order it was written in
        std::ranges::sort(scriptFields, {}, &FieldInfo::name);
        fields.insert(fields.end(), std::make_move_iterator(scriptFields.begin()),
                      std::make_move_iterator(scriptFields.end()));
        return fields;
    }

    void LuaComponent::SetEditorFields(const nlohmann::json &values, ReferenceResolver *resolver)
    {
        if (!values.is_object())
        {
            return;
        }

        const EntryScope budget;
        if (const auto found = values.find("scriptUUID"); found != values.end())
        {
            if (!found->is_string())
            {
                throw std::invalid_argument("A LuaComponent needs a script: scriptUUID can't be null");
            }
            const auto uuid = Math::UUID::FromString(found->get<std::string>());
            const IO::AssetMetadata *meta = uuid.has_value() ? IO::ResourceLoader::Instance().GetMetadata(uuid.value()) : nullptr;
            if (meta == nullptr)
            {
                throw std::invalid_argument(std::format("Script not found: {}", found->get<std::string>()));
            }
            if (meta->resourceType != LuaScript::ResourceTypeName)
            {
                throw std::invalid_argument(std::format("Asset {} is a {}; field 'scriptUUID' expects LuaScript",
                                                        found->get<std::string>(), meta->resourceType));
            }
            // The script it already runs: nothing to reload, unless it failed to load (choosing it again retries)
            if (meta->resourcePath != _scriptPath || _hasMissingScript)
            {
                SetScript(meta->resourcePath);
            }
        }

        if (const auto found = values.find("scriptData"); found != values.end() && found->is_object())
        {
            if (!_scriptData.is_object())
            {
                _scriptData = nlohmann::json::object();
            }
            const std::vector<FieldInfo> fields = DescribeFields();
            for (const auto &[fieldName, fieldValue] : found->items())
            {
                // An integer field is stored as an integer, whatever the client's number looked like
                const auto field = std::ranges::find_if(fields, [&fieldName](const FieldInfo &candidate)
                {
                    return candidate.container == "scriptData" && candidate.name == fieldName;
                });
                if (field != fields.end() && field->kind == FieldKind::PrefabRef && fieldValue.is_null())
                {
                    _scriptData[fieldName] = ""; // none, saved one way
                    continue;
                }
                _scriptData[fieldName] = field != fields.end() ? ClampFieldValue(*field, fieldValue)
                                                               : JsonLimits::IterativeCopy(fieldValue);
            }
            InjectFieldsIntoScript();
            if (resolver != nullptr)
            {
                // References are objects of the scene: found once the caller resolves
                resolver->AddPendingReference([this, resolver]()
                {
                    ResolveReferences(_scriptData, resolver);
                });
            }
        }
    }

    void LuaComponent::InjectField(const std::string &key, const nlohmann::json &value)
    {
        if (!_scriptInstance.valid())
            return;

        GuardedAccess([&]
        {
            const sol::optional<sol::table> fieldsTable = _scriptInstance["SerializableFields"];
            if (fieldsTable && IsPrefabDeclaration(fieldsTable->get<sol::object>(key)))
                InjectPrefabField(key, value);
            else if (value.is_number_float())
                _scriptInstance[key] = value.get<float>();
            else if (value.is_number_integer())
                _scriptInstance[key] = value.get<std::int64_t>();
            else if (value.is_boolean())
                _scriptInstance[key] = value.get<bool>();
            else if (value.is_string())
                _scriptInstance[key] = value.get<std::string>();
            else if (value.is_object())
                InjectVectorValue(_scriptInstance, key, value, fieldsTable);
        });
    }

    nlohmann::json LuaComponent::DescribeDecisions()
    {
        nlohmann::json described = nlohmann::json::array();
        if (!_scriptInstance.valid() || !LuaRuntime::RunsScripts())
        {
            return described;
        }
        const EntryScope budget;
        GuardedAccess([&]
        {
            const sol::protected_function describe =
                sol::state_view(_scriptInstance.lua_state()).registry()[kDescribeDecisions];
            const sol::protected_function_result result = describe(_scriptInstance);
            if (result.valid())
            {
                // An empty table is an object to LuaToJson
                if (nlohmann::json list = LuaToJson(result.get<sol::object>()); list.is_array())
                {
                    described = std::move(list);
                }
            }
        });
        return described;
    }

    nlohmann::json LuaComponent::SerializeReplicated(const std::span<const FieldInfo> replicated)
    {
        nlohmann::json json = Serialize();
        if (replicated.empty() || !_scriptInstance.valid() || !LuaRuntime::RunsScripts())
        {
            return json;
        }
        if (!json.contains("scriptData") || !json["scriptData"].is_object())
        {
            json["scriptData"] = nlohmann::json::object();
        }
        nlohmann::json &data = json["scriptData"];

        const EntryScope budget;
        lua_State *const luaState = _scriptInstance.lua_state();
        // The live values, read with Lua's own API into plain data (as DescribeFields reads the declarations)
        GuardedAccess([&]
        {
            lua_State *state = luaState;
            const int base = lua_gettop(state);
            _scriptInstance.push(state);
            const int instance = lua_gettop(state);
            for (const FieldInfo &field : replicated)
            {
                if (field.container != "scriptData")
                {
                    continue;
                }
                lua_getfield(state, instance, field.name.c_str());
                const int type = lua_type(state, -1);
                switch (field.kind)
                {
                case FieldKind::Bool:
                    if (type == LUA_TBOOLEAN)
                    {
                        data[field.name] = lua_toboolean(state, -1) != 0;
                    }
                    break;
                case FieldKind::Int:
                    if (type == LUA_TNUMBER)
                    {
                        if (lua_isinteger(state, -1) != 0)
                        {
                            data[field.name] = static_cast<std::int64_t>(lua_tointeger(state, -1));
                        }
                        else
                        {
                            const double number = static_cast<double>(lua_tonumber(state, -1));
                            if (std::isfinite(number) && std::fabs(number) < 9.0e18)
                            {
                                data[field.name] = static_cast<std::int64_t>(std::llround(number));
                            }
                        }
                    }
                    break;
                case FieldKind::Float:
                    if (type == LUA_TNUMBER)
                    {
                        data[field.name] = static_cast<double>(lua_tonumber(state, -1));
                    }
                    break;
                case FieldKind::String:
                    if (type == LUA_TSTRING)
                    {
                        std::size_t length = 0;
                        const char *text = lua_tolstring(state, -1, &length);
                        data[field.name] = std::string(text, length);
                    }
                    break;
                case FieldKind::Vector3:
                    if (sol::stack_object(state, -1).is<Math::Vector3>())
                    {
                        const auto vector = sol::stack_object(state, -1).as<Math::Vector3>();
                        data[field.name] = {{"x", vector.x}, {"y", vector.y}, {"z", vector.z}};
                    }
                    break;
                // Not replicable from a script (IsLuaReplicableKind): read for a native plugin's get_field
                case FieldKind::Vector2:
                    if (sol::stack_object(state, -1).is<Math::Vector2>())
                    {
                        const auto vector = sol::stack_object(state, -1).as<Math::Vector2>();
                        data[field.name] = {{"x", vector.x}, {"y", vector.y}};
                    }
                    break;
                case FieldKind::Color:
                    if (sol::stack_object(state, -1).is<Common::Color>())
                    {
                        const auto color = sol::stack_object(state, -1).as<Common::Color>();
                        data[field.name] = {{"r", color.r}, {"g", color.g}, {"b", color.b}, {"a", color.a}};
                    }
                    break;
                case FieldKind::GameObjectRef:
                    if (type == LUA_TNIL)
                    {
                        data[field.name] = nullptr;
                    }
                    else if (sol::stack_object(state, -1).is<GameObjectRef>())
                    {
                        const GameObject::Ptr object = sol::stack_object(state, -1).as<GameObjectRef>().Lock();
                        nlohmann::json reference = nlohmann::json::object();
                        reference["$ref"] = object ? nlohmann::json(object->GetUUID().ToString()) : nlohmann::json();
                        data[field.name] = std::move(reference);
                    }
                    break;
                default:
                    break;
                }
                lua_pop(state, 1);
            }
            lua_settop(state, base);
        });
        return json;
    }

    void LuaComponent::InjectReference(const std::string &key, const nlohmann::json &reference,
                                       const ReferenceResolver &resolver)
    {
        if (!_scriptInstance.valid())
        {
            return;
        }
        const std::optional<Math::UUID> uuid =
            reference.is_string() ? Math::UUID::FromString(reference.get<std::string>()) : std::nullopt;
        GuardedAccess([&]
        {
            const sol::optional<sol::table> fieldsTable = _scriptInstance["SerializableFields"];
            const sol::object declared = fieldsTable ? fieldsTable->get<sol::object>(key) : sol::object();
            const std::string type =
                declared.is<sol::table>() ? declared.as<sol::table>().get_or<std::string>("type", "") : std::string{};
            _scriptInstance[key] = sol::lua_nil;
            if (!uuid)
            {
                return;
            }
            if (type == "GameObject")
            {
                if (GameObject *object = resolver.FindGameObject(*uuid))
                {
                    _scriptInstance[key] = GameObjectRef(*object);
                }
            }
            else if (IsComponentType(type))
            {
                if (Component *component = resolver.FindComponent(*uuid))
                {
                    _scriptInstance[key] = Bindings::ComponentToLua(*component, _scriptInstance.lua_state());
                }
            }
        });
    }

    void LuaComponent::ApplyReplicated(const nlohmann::json &values, ReferenceResolver *resolver)
    {
        if (!values.is_object())
        {
            return;
        }
        const auto found = values.find("scriptData");
        if (found == values.end() || !found->is_object())
        {
            return;
        }
        const EntryScope budget;
        if (!_scriptData.is_object())
        {
            _scriptData = nlohmann::json::object();
        }
        for (const auto &entry : found->items())
        {
            // Plain values only (the codecs make nothing else, nor does a native plugin's set_field but for a reference):
            // no nesting to copy without recursion
            _scriptData[entry.key()] = entry.value();
            const bool isReference = entry.value().is_object() && entry.value().contains("$ref");
            if (resolver != nullptr && (isReference || entry.value().is_null()))
            {
                InjectReference(entry.key(), isReference ? entry.value().at("$ref") : nlohmann::json(), *resolver);
                continue;
            }
            InjectField(entry.key(), entry.value());
        }
    }

    std::vector<std::string> LuaComponent::FindTickStateOutsideSnapshot(const bool networked) const
    {
        if (!_scriptInstance.valid() || !LuaRuntime::RunsScripts())
        {
            return {};
        }
        std::set<std::string, std::less<>> replicated;
        if (networked)
        {
            for (const FieldInfo &field : DescribeFields())
            {
                if (field.replicated)
                {
                    replicated.insert(field.name);
                }
            }
        }
        // DescribeFields can run the script's metamethods, which may retire the instance
        if (!_scriptInstance.valid())
        {
            return {};
        }
        lua_State *const state = _scriptInstance.lua_state();
        if (state == nullptr || !lua_checkstack(state, 4))
        {
            return {};
        }
        const int base = lua_gettop(state);
        _scriptInstance.push(state);
        std::vector<std::string> findings;
        // The instance's metatable is the class the script returned (CreateScriptInstance); a raw read, no metamethod
        if (lua_getmetatable(state, -1) != 0 && lua_type(state, -1) == LUA_TTABLE)
        {
            const auto *const animator = GetGameObject().GetComponent<Animation::Animator>();
            findings = LintTickState(state, -1, replicated, animator != nullptr && animator->IsSimulated());
        }
        lua_settop(state, base);
        return findings;
    }

    void LuaComponent::SetScriptData(const nlohmann::json &data)
    {
        const EntryScope budget;
        _scriptData = JsonLimits::IterativeCopy(data);
        InjectFieldsIntoScript();
    }

    template <typename T>
    T LuaComponent::GetField(const std::string &fieldName, T defaultValue) const
    {
        if (_scriptData.contains(fieldName))
        {
            return _scriptData[fieldName].get<T>();
        }
        return defaultValue;
    }

    template <typename T>
    void LuaComponent::SetField(const std::string &fieldName, const T &value)
    {
        _scriptData[fieldName] = value;

        if (_scriptInstance.valid())
        {
            GuardedAccess([&] { _scriptInstance[fieldName] = value; });
        }
    }

    // Defined here rather than in the header, so instantiate the field types scripts support
    template int LuaComponent::GetField<int>(const std::string &, int) const;
    template float LuaComponent::GetField<float>(const std::string &, float) const;
    template bool LuaComponent::GetField<bool>(const std::string &, bool) const;
    template std::string LuaComponent::GetField<std::string>(const std::string &, std::string) const;
    template void LuaComponent::SetField<int>(const std::string &, const int &);
    template void LuaComponent::SetField<float>(const std::string &, const float &);
    template void LuaComponent::SetField<bool>(const std::string &, const bool &);
    template void LuaComponent::SetField<std::string>(const std::string &, const std::string &);

    void LuaComponent::ReloadScript()
    {
        if (!_script)
        {
            // Try to reload the script if it was missing before
            SetScript(_scriptPath);
            return;
        }

        // The loader's copy is the current one: a file deleted and put back is a new object, and this component's
        // own would hold the old source
        if (auto current = IO::ResourceLoader::Instance().GetCached<LuaScript>(_scriptPath))
        {
            _script = std::move(current);
        }

        // Saved fields (and resolved references) carry over, fields the new version adds get their
        // defaults, and the old instance is retired properly: see LoadScriptInstance
        if (!LuaRuntime::RunsScripts())
        {
            LoadDeclaration(true, false);
        }
        else
        {
            LoadScriptInstance(true, false);
        }

        Logger::Info(std::format("Reloaded script: {}", _scriptPath.ToString()));
    }

    void LuaComponent::RetargetScript(const IO::ResourcePath &path)
    {
        if (!_scriptPath.IsValid() || _scriptPath == path)
        {
            return;
        }
        _scriptPath = path;
        // The loader moved its cached LuaScript to the new path: normally the object this component holds already
        if (auto current = IO::ResourceLoader::Instance().GetCached<LuaScript>(path))
        {
            _script = std::move(current);
        }
        if (_script)
        {
            _script->profilerNames.clear(); // they have the old path
        }
        if (!_script)
        {
            return; // a missing script subscribed to nothing; ReloadScript's SetScript now tries the new path
        }
        // Reloads are announced by module name, which is the path's: follow it
        const std::string moduleName = LuaRuntime::PathToModuleName(path);
        UnsubscribeReload();
        if (!LuaRuntime::RunsScripts())
        {
            ScriptDeclarationCache::Instance().Subscribe(moduleName, [this]() { ReloadScript(); }, this);
            return;
        }
        LuaRuntime::Instance().RegisterReloadCallback(moduleName, [this]()
        {
            ReloadScript();
        }, this);
    }

    // Add getter for missing script status
    bool LuaComponent::HasMissingScript() const
    {
        RetryRefusedDeclaration(); // a refused reading is not a missing script: it is asked again first
        return _hasMissingScript;
    }

    const IO::ResourcePath& LuaComponent::GetScriptPath() const
    {
        return _scriptPath;
    }

    // Register with ComponentRegistry
    namespace
    {
        struct LuaComponentRegistrar
        {
            LuaComponentRegistrar()
            {
                ComponentRegistry::Instance().Register(
                    "LuaComponent",
                    [](GameObject &go) -> std::unique_ptr<Component>
                    {
                        return std::make_unique<LuaComponent>(go);
                    });
            }
        } g_luaComponentRegistrar;

        struct LuaScriptLoaderRegistrar
        {
            LuaScriptLoaderRegistrar()
            {
                IO::Resources::Instance().RegisterSimpleLoader<LuaScript>(".lua");
            }
        } g_luaScriptLoader;
    }
}

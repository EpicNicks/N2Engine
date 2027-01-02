#include "engine/scripting/LuaSystems.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <sol/sol.hpp>

#include "LuaChunkView.hpp"
#include "LuaEntityValues.hpp"
#include "LuaParallelSystem.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityJson.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/LuaScript.hpp"
#include "engine/scripting/ScriptDeclarationCache.hpp"
#include "engine/scripting/bindings/LuaBindings.hpp"

namespace N2Engine::Scripting
{
    namespace
    {
        constexpr std::string_view kFolder = "entity-systems";
        constexpr std::size_t kMaxNames = 64; // components of one system, and fields of one component
        constexpr std::uint64_t kNoLimit = std::uint64_t{1} << 60; // instructions
        constexpr std::uint64_t kParallelMillis = 5000;            // one chunk, on any thread

        /// What a file says, checked
        struct Definition
        {
            ECS::SystemStage stage = ECS::SystemStage::Fixed;
            int order = 0;
            bool parallel = false;
            std::vector<std::string> writes;
            std::vector<std::string> reads;
            std::vector<std::string> without;
            std::vector<ECS::ComponentDesc> components;
            sol::main_protected_function update;
        };

        /// A loaded system. The stores' systems share it, so it lives as long as one of them runs it.
        struct Loaded
        {
            std::string name; // "entity-systems.steer"
            std::string source;
            Definition definition;
        };

        /// One in a store
        struct Running
        {
            std::shared_ptr<const Loaded> loaded;
            LuaChunkView view;
            bool stopped = false; // it reached a script limit
        };

        struct File
        {
            std::string source;             // as it was read, to see a change
            std::shared_ptr<Loaded> loaded; // null when it is wrong
        };

        [[noreturn]] void Wrong(const std::string &why)
        {
            throw std::invalid_argument(why);
        }

        bool IsName(const std::string_view name)
        {
            return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](const char c)
            {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            });
        }

        /// A name that a file may give a component of its own
        bool IsComponentName(const std::string &name)
        {
            // The chunk's own names, and the engine's types
            static const std::set<std::string, std::less<>> taken{
                "count", "entities", "Create", "Destroy", "Set", "Remove",
                "Position", "Rotation", "Scale", "Velocity", "Lifetime", "Tint", "Parent", "Look",
                "Sprite", "Networked", "Body", "Steering", "Seek", "Flee", "BodyShape"};
            return IsName(name) && !taken.contains(name);
        }

        std::vector<std::string> ReadNames(const sol::table &from, const char *key)
        {
            std::vector<std::string> names;
            const sol::object value = from.raw_get<sol::object>(key);
            if (value.get_type() == sol::type::lua_nil)
            {
                return names;
            }
            if (value.get_type() != sol::type::table)
            {
                Wrong(std::format("'{}' must be a list of component names", key));
            }
            const sol::table list = value.as<sol::table>();
            for (std::size_t i = 1; i <= list.size(); ++i)
            {
                const sol::object name = list.raw_get<sol::object>(i);
                if (name.get_type() != sol::type::string || names.size() >= kMaxNames)
                {
                    Wrong(std::format("'{}' must be a list of at most {} component names", key, kMaxNames));
                }
                names.push_back(name.as<std::string>());
            }
            return names;
        }

        /// The kind of a default value, or of a table {type = "int", default = 5}
        std::optional<ECS::FieldKind> KindOf(const sol::object &value, sol::object &byDefault)
        {
            byDefault = value;
            switch (value.get_type())
            {
            case sol::type::boolean:
                return ECS::FieldKind::Bool;
            case sol::type::number:
                return ECS::FieldKind::Float;
            case sol::type::table:
            {
                const auto table = value.as<sol::table>();
                const sol::object type = table.raw_get<sol::object>("type");
                byDefault = table.raw_get<sol::object>("default");
                return type.get_type() == sol::type::string ? ECS::FieldKindCalled(type.as<std::string>()) : std::nullopt;
            }
            default:
                break;
            }
            // An engine value: the one kind that takes it
            using enum ECS::FieldKind;
            std::array<std::byte, 16> scratch{};
            for (const ECS::FieldKind kind : {Vector2, Vector3, Vector4, Quaternion, Color})
            {
                const auto pushed = sol::stack::push(value.lua_state(), value);
                const bool fits = ReadFieldValue(value.lua_state(), -1, kind, scratch.data());
                lua_pop(value.lua_state(), pushed);
                if (fits)
                {
                    return kind;
                }
            }
            return std::nullopt;
        }

        /// components = { Heat = { degrees = 20.0, ticks = { type = "int", default = 3 } } }
        ECS::ComponentDesc ReadComponent(const std::string &name, const sol::table &fields)
        {
            struct Field
            {
                std::string name;
                ECS::FieldKind kind;
                sol::object byDefault;
            };
            std::vector<Field> read;
            for (const auto &[key, value] : fields)
            {
                if (read.size() >= kMaxNames)
                {
                    Wrong(std::format("components.{} has more than {} fields", name, kMaxNames));
                }
                Field field;
                field.name = key.get_type() == sol::type::string ? key.as<std::string>() : std::string();
                const auto kind = IsName(field.name) ? KindOf(value, field.byDefault) : std::nullopt;
                if (!kind)
                {
                    Wrong(std::format("components.{}.{}: a field is a name with a number, a boolean, a vector, a colour or "
                                      "{{type = \"int\", default = 5}} (bool, int, float, vector2, vector3, vector4, "
                                      "quaternion, color, entity, asset)", name, field.name));
                }
                field.kind = *kind;
                read.push_back(std::move(field));
            }
            std::vector<ECS::FieldDesc> named;
            for (const Field &field : read)
            {
                named.push_back({.name = field.name, .kind = field.kind});
            }
            ECS::ComponentDesc desc = ECS::LayOut(name, std::move(named));
            for (const Field &from : read)
            {
                if (from.byDefault.get_type() == sol::type::lua_nil)
                {
                    continue;
                }
                const ECS::FieldDesc &field = *std::ranges::find(desc.fields, from.name, &ECS::FieldDesc::name);
                lua_State *const L = from.byDefault.lua_state();
                const auto pushed = sol::stack::push(L, from.byDefault);
                const bool fits = ReadFieldValue(L, -1, field.kind, desc.defaults.data() + field.offset);
                lua_pop(L, pushed);
                if (!fits)
                {
                    Wrong(std::format("components.{}.{}: its default does not fit its type", name, field.name));
                }
            }
            return desc;
        }

        std::vector<ECS::ComponentDesc> ReadComponents(const sol::object &value)
        {
            std::vector<ECS::ComponentDesc> components;
            if (value.get_type() == sol::type::lua_nil)
            {
                return components;
            }
            if (value.get_type() != sol::type::table)
            {
                Wrong("'components' must be a table of components by name");
            }
            for (const auto &[key, fields] : value.as<sol::table>())
            {
                const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : std::string();
                if (!IsComponentName(name) || fields.get_type() != sol::type::table)
                {
                    Wrong(std::format("components: '{}' must be a name of letters, digits and '_' that the engine does not "
                                      "use, with a table of fields", name));
                }
                components.push_back(ReadComponent(name, fields.as<sol::table>()));
            }
            std::ranges::sort(components, {}, &ECS::ComponentDesc::name);
            return components;
        }

        /// As KindOf, of a field that was read without running the file
        std::optional<ECS::FieldKind> KindOf(const DeclaredField &field)
        {
            if (field.isDefinition)
            {
                return ECS::FieldKindCalled(field.declaredType);
            }
            switch (field.defaultKind)
            {
            case LuaDefaultKind::Integer:
            case LuaDefaultKind::Float:
                return ECS::FieldKind::Float;
            case LuaDefaultKind::Bool:
                return ECS::FieldKind::Bool;
            case LuaDefaultKind::Vector2:
                return ECS::FieldKind::Vector2;
            case LuaDefaultKind::Vector3:
                return ECS::FieldKind::Vector3;
            case LuaDefaultKind::Vector4:
                return ECS::FieldKind::Vector4;
            case LuaDefaultKind::Color:
                return ECS::FieldKind::Color;
            default:
                return std::nullopt;
            }
        }

        /// ReadComponent, of a component that was read without running the file. Throws std::invalid_argument when nothing can
        /// be said of it; a default that cannot be read goes to `problems`.
        ECS::ComponentDesc ReadComponent(const DeclaredComponent &component, std::vector<std::string> &problems)
        {
            if (!IsComponentName(component.name))
            {
                Wrong("its name is not letters, digits and '_', or is one of the engine's");
            }
            if (!component.problem.empty())
            {
                Wrong(component.problem);
            }
            std::vector<ECS::FieldDesc> fields;
            for (const DeclaredField &field : component.fields)
            {
                const auto kind = IsName(field.name) ? KindOf(field) : std::nullopt;
                if (!kind)
                {
                    Wrong(std::format("the type of its field '{}' cannot be told without running the file: write "
                                      "{{type = \"quaternion\", default = ...}}", field.name));
                }
                fields.push_back({.name = field.name, .kind = *kind});
            }
            ECS::ComponentDesc desc = ECS::LayOut(component.name, std::move(fields));
            const bool whole = ECS::WholeField(desc) != nullptr;
            for (const DeclaredField &field : component.fields)
            {
                std::vector<std::string> wrong;
                if (field.unevaluable)
                {
                    wrong.push_back(std::format("{}.{}: {}", component.name, field.name, field.unevaluableReason));
                }
                else if (!field.defaultValue.is_null())
                {
                    wrong = ECS::SetFromJson(
                        desc, whole ? field.defaultValue : nlohmann::json{{field.name, field.defaultValue}}, desc.defaults);
                }
                problems.insert(problems.end(), wrong.begin(), wrong.end());
            }
            return desc;
        }

        /// Throws std::invalid_argument with what is wrong
        Definition ReadDefinition(const sol::table &table)
        {
            static constexpr std::array<std::string_view, 8> keys{"stage",   "order",      "parallel", "reads",
                                                                  "writes", "without", "components", "update"};
            for (const auto &[key, value] : table)
            {
                const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : "(not a name)";
                if (std::ranges::find(keys, name) == keys.end())
                {
                    // A misspelt key would otherwise be silence
                    Wrong(std::format("unknown key '{}'. Expected stage, order, parallel, reads, writes, without, components or update",
                                      name));
                }
            }
            Definition definition;
            const sol::object stage = table.raw_get<sol::object>("stage");
            const std::string stageName = stage.get_type() == sol::type::lua_nil  ? "fixed"
                                          : stage.get_type() == sol::type::string ? stage.as<std::string>()
                                                                                  : "";
            if (stageName != "fixed" && stageName != "frame")
            {
                Wrong("'stage' must be \"fixed\" or \"frame\"");
            }
            definition.stage = stageName == "frame" ? ECS::SystemStage::Frame : ECS::SystemStage::Fixed;
            const sol::object order = table.raw_get<sol::object>("order");
            if (order.get_type() != sol::type::lua_nil)
            {
                if (!order.is<int>())
                {
                    Wrong("'order' must be a whole number");
                }
                definition.order = order.as<int>();
            }
            const sol::object parallel = table.raw_get<sol::object>("parallel");
            if (parallel.get_type() != sol::type::lua_nil && parallel.get_type() != sol::type::boolean)
            {
                Wrong("'parallel' must be true or false");
            }
            definition.parallel = parallel.get_type() == sol::type::boolean && parallel.as<bool>();
            definition.reads = ReadNames(table, "reads");
            definition.writes = ReadNames(table, "writes");
            definition.without = ReadNames(table, "without");
            if (definition.reads.empty() && definition.writes.empty())
            {
                Wrong("it names no component in 'reads' or 'writes'");
            }
            std::set<std::string_view> names;
            for (const auto *list : {&definition.reads, &definition.writes, &definition.without})
            {
                for (const std::string &name : *list)
                {
                    if (!names.insert(name).second)
                    {
                        Wrong(std::format("it names '{}' twice", name));
                    }
                }
            }
            definition.components = ReadComponents(table.raw_get<sol::object>("components"));
            const sol::object update = table.raw_get<sol::object>("update");
            if (update.get_type() != sol::type::function)
            {
                Wrong("'update' must be a function(chunk, dt)");
            }
            definition.update = update.as<sol::main_protected_function>();
            return definition;
        }

        /// Whether two files mean the same component
        bool SameComponent(const ECS::ComponentDesc &a, const ECS::ComponentDesc &b)
        {
            return a.size == b.size && a.defaults == b.defaults &&
                   std::ranges::equal(a.fields, b.fields, [](const ECS::FieldDesc &x, const ECS::FieldDesc &y)
                                      { return x.name == y.name && x.kind == y.kind && x.offset == y.offset; });
        }

        /// One chunk, on the main thread. Throws std::runtime_error with the script's error.
        void RunChunkOf(Running &system, const ECS::ChunkView &chunk)
        {
            if (system.stopped)
            {
                return;
            }
            LuaRuntime &runtime = LuaRuntime::Instance();
            const LuaBudgetScope budget;
            const Definition &definition = system.loaded->definition;
            // Time is the tick clock in a network mode, as in OnFixedUpdate
            std::optional<Bindings::SimCallbackScope> simulation;
            if (definition.stage == ECS::SystemStage::Fixed)
            {
                simulation.emplace();
            }
            lua_State *const L = runtime.GetState();
            definition.update.push(L);
            int status = LUA_OK;
            if (system.view.Run(chunk, status))
            {
                return;
            }
            const std::string raw = lua_type(L, -1) == LUA_TSTRING
                                        ? std::string(lua_tostring(L, -1))
                                        : std::format("(a {} error value)", luaL_typename(L, -1));
            lua_pop(L, 1);
            const std::string error = runtime.LimitAwareError(raw, status == LUA_ERRMEM);
            if (LuaRuntime::IsLimitError(error))
            {
                system.stopped = true; // or it would take that long in every frame
                throw std::runtime_error(error + ": it is stopped until its file changes or the scene starts again");
            }
            throw std::runtime_error(error);
        }

        /// The system for a store. Throws std::invalid_argument when it names a component nobody has.
        ECS::EntitySystem MakeSystem(const std::shared_ptr<const Loaded> &loaded)
        {
            const Definition &definition = loaded->definition;
            std::vector<LuaChunkView::Component> components;
            const auto find = [&](const std::vector<std::string> &names, const bool inChunk, const bool write)
            {
                std::vector<ECS::ComponentId> types;
                for (const std::string &name : names)
                {
                    const ECS::ComponentId type = ECS::ComponentTypes::Find(name);
                    if (!type.IsValid())
                    {
                        Wrong(std::format("there is no entity component '{}'", name));
                    }
                    types.push_back(type);
                    if (inChunk)
                    {
                        components.push_back({name, type, write});
                    }
                }
                return types;
            };
            ECS::EntitySystem system;
            system.name = loaded->name;
            system.source = loaded->name; // its module name (PathToModuleName), back to its file
            std::ranges::replace(system.source, '.', '/');
            system.source = "res://" + system.source + ".lua";
            system.stage = definition.stage;
            system.order = definition.order;
            system.writes = find(definition.writes, true, true);
            system.reads = find(definition.reads, true, false);
            system.without = find(definition.without, false, false);
            system.onError = [name = loaded->name, said = std::set<std::string>()](const std::string &why) mutable
            {
                if (said.size() < 100 && said.insert(why).second)
                {
                    Logger::Error(std::format("The entity system {} failed: {} (said once)", name, why));
                }
            };
            if (definition.parallel)
            {
                const std::uint64_t limit = LuaRuntime::Instance().GetLimits().instructionsPerEntry;
                const auto parallel = std::make_shared<LuaParallelSystem>(
                    loaded->source, "@" + loaded->name, std::move(components),
                    SandboxBudget{.instructions = limit != 0 ? limit : kNoLimit, .maxMillis = kParallelMillis});
                parallel->Prepare(1); // what is wrong with it is known now, not in the first run
                system.begin = [parallel](const unsigned threads) { parallel->Prepare(threads); };
                system.update = [parallel](const ECS::ChunkView &chunk) { parallel->Run(chunk); };
                return system;
            }
            const auto running = std::make_shared<Running>();
            running->loaded = loaded;
            std::string error;
            if (!running->view.Make(LuaRuntime::Instance().GetState(), components, error))
            {
                Wrong(error);
            }
            system.serial = true;
            system.update = [running](const ECS::ChunkView &chunk) { RunChunkOf(*running, chunk); };
            return system;
        }
    }

    struct LuaSystems::Impl
    {
        std::map<std::string, File> files; // by module name

        /// Reads a module's table; null, with what is wrong in the log, when there is anything
        std::shared_ptr<Loaded> Read(const std::string &name, const std::string &source, const sol::table &table) const
        {
            LuaRuntime &runtime = LuaRuntime::Instance();
            const std::uint64_t panicsBefore = runtime.PanicCount();
            try
            {
                // The references below are made outside a protected call: free slots for all of them first
                std::string error;
                if (!runtime.ReserveReferences(4 * static_cast<int>(kMaxNames), error))
                {
                    Wrong(error);
                }
                if (!table.valid())
                {
                    Wrong("it could not be loaded");
                }
                auto loaded = std::make_shared<Loaded>();
                loaded->name = name;
                loaded->source = source;
                loaded->definition = ReadDefinition(table);
                for (const ECS::ComponentDesc &component : loaded->definition.components)
                {
                    for (const auto &[otherName, other] : files)
                    {
                        if (!other.loaded || otherName == name)
                        {
                            continue;
                        }
                        const auto &theirs = other.loaded->definition.components;
                        const auto same = std::ranges::find(theirs, component.name, &ECS::ComponentDesc::name);
                        if (same != theirs.end() && !SameComponent(*same, component))
                        {
                            Wrong(std::format("{} describes the component '{}' otherwise", otherName, component.name));
                        }
                    }
                }
                for (const ECS::ComponentDesc &component : loaded->definition.components)
                {
                    static_cast<void>(ECS::ComponentTypes::Redefine(component));
                }
                if (loaded->definition.parallel)
                {
                    Logger::Info(std::format("The entity system {} has parallel = true: it runs on several threads, without "
                                             "the engine API", name));
                }
                return loaded;
            }
            catch (const std::exception &e)
            {
                runtime.RecoverAfterPanic(panicsBefore);
                Logger::Error(std::format("The entity system {} is left out: {}", name, runtime.LimitAwareError(e.what())));
            }
            return nullptr;
        }

        static void Add(ECS::Entities &entities, const std::shared_ptr<Loaded> &loaded)
        {
            try
            {
                entities.AddSystem(MakeSystem(loaded));
            }
            catch (const std::exception &e)
            {
                Logger::Error(std::format("The entity system {} is left out: {}", loaded->name, e.what()));
            }
        }

        /// The module was loaded again: its system in the current scene is replaced. When the new one is wrong the old one
        /// stays, so a slip while editing does not stop the crowd.
        void Reloaded(const std::string &name, const std::string &source)
        {
            const auto table = LuaRuntime::Instance().GetModule(name);
            if (!table)
            {
                return;
            }
            auto loaded = Read(name, source, *table);
            if (!loaded)
            {
                return;
            }
            File &file = files[name];
            file.loaded = std::move(loaded);
            file.source = source;
            Scene *const scene = SceneManager::GetCurScene();
            if (ECS::Entities *const entities = scene != nullptr ? scene->GetEntities() : nullptr)
            {
                entities->RemoveSystem(name);
                Add(*entities, file.loaded);
            }
        }
    };

    LuaSystems::LuaSystems() : _impl(new Impl) {}
    LuaSystems::~LuaSystems() = default;

    LuaSystems &LuaSystems::Instance()
    {
        // Never freed: what it holds is in the Lua state, which may be gone when statics end
        static LuaSystems &systems = *new LuaSystems;
        return systems;
    }

    void LuaSystems::Load()
    {
        if (!LuaRuntime::RunsScripts())
        {
            return;
        }
        ECS::RegisterBuiltInTypes();
        IO::ResourceLoader &loader = IO::ResourceLoader::Instance();
        std::set<std::string> there;
        for (const IO::ResourcePath &path : loader.AssetsUnder(IO::ResourcePath(IO::PathType::Resource, std::string(kFolder))))
        {
            if (!path.GetPath().ends_with(".lua"))
            {
                continue;
            }
            const auto script = loader.Load<LuaScript>(path);
            const std::string name = LuaRuntime::PathToModuleName(path);
            there.insert(name);
            if (!script)
            {
                Logger::Error(std::format("The entity system {} is left out: its file cannot be read", name));
                _impl->files.erase(name);
                continue;
            }
            LuaRuntime &runtime = LuaRuntime::Instance();
            if (!runtime.Initialize())
            {
                return; // it logged why
            }
            const auto known = _impl->files.find(name);
            if (known != _impl->files.end() && known->second.source == script->GetSourceCode())
            {
                continue;
            }
            if (known == _impl->files.end())
            {
                runtime.RegisterReloadCallback(name, [this, name, path]
                {
                    const auto changed = IO::ResourceLoader::Instance().Load<LuaScript>(path);
                    _impl->Reloaded(name, changed ? changed->GetSourceCode() : std::string());
                }, this);
            }
            const LuaBudgetScope budget;
            // In the table before it runs: a file that is wrong is not read again until it changes
            File &file = _impl->files[name];
            file.source = script->GetSourceCode();
            file.loaded = _impl->Read(name, file.source, runtime.LoadScriptAsModule(path, script.get()));
        }
        for (auto file = _impl->files.begin(); file != _impl->files.end();)
        {
            if (there.contains(file->first))
            {
                ++file;
                continue;
            }
            LuaRuntime::Instance().ClearReloadCallbacks(file->first);
            file = _impl->files.erase(file);
        }
    }

    void LuaSystems::AddTo(ECS::Entities &entities)
    {
        Load();
        for (const File &file : _impl->files | std::views::values)
        {
            if (file.loaded)
            {
                Impl::Add(entities, file.loaded);
            }
        }
    }

    std::vector<ECS::ComponentDesc> LuaSystems::DescribedComponents(std::vector<std::string> &problems)
    {
        std::map<std::string, ECS::ComponentDesc> components; // two files may describe the same one
        IO::ResourceLoader &loader = IO::ResourceLoader::Instance();
        for (const IO::ResourcePath &path : loader.AssetsUnder(IO::ResourcePath(IO::PathType::Resource, std::string(kFolder))))
        {
            if (!path.GetPath().ends_with(".lua"))
            {
                continue;
            }
            const auto say = [&](const std::string &what) { problems.push_back(std::format("{}: {}", path.ToString(), what)); };
            const auto script = loader.Load<LuaScript>(path);
            if (!script)
            {
                say("the file cannot be read");
                continue;
            }
            const auto declaration = ScriptDeclarationCache::Instance().Get(path, script->GetSourceCode());
            std::ranges::for_each(declaration->errors, say);
            for (const DeclaredComponent &component : declaration->components)
            {
                std::vector<std::string> wrong;
                try
                {
                    components.try_emplace(component.name, ReadComponent(component, wrong));
                }
                catch (const std::invalid_argument &e)
                {
                    wrong.push_back(std::format("{}: {}", component.name, e.what()));
                }
                std::ranges::for_each(wrong, say);
            }
        }
        std::vector<ECS::ComponentDesc> described;
        for (ECS::ComponentDesc &component : components | std::views::values)
        {
            described.push_back(std::move(component));
        }
        return described;
    }

    std::vector<std::string> LuaSystems::Names() const
    {
        std::vector<std::string> names;
        for (const auto &[name, file] : _impl->files)
        {
            if (file.loaded)
            {
                names.push_back(name);
            }
        }
        return names;
    }
}

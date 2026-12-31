#include "engine/scripting/ScriptProfile.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <sol/sol.hpp>

#include "engine/Logger.hpp"

namespace N2Engine::Scripting::ScriptProfile
{
    namespace
    {
        struct ScriptScope
        {
            Profiling::OpenScope scope;
            Profiling::NameId name = 0;
            bool measure = false;
        };

        // Scripts run on the main thread. Kept from call to call, so a scope allocates only when it is the deepest yet.
        std::vector<ScriptScope> open;

        // Where the innermost call into Lua found the stack: its End must not close the scopes of the call around it
        std::size_t entryBase = 0;

        void Push(const Profiling::NameId name, const bool measure)
        {
            open.push_back({Profiling::BeginScope(name), name, measure});
        }

        void Pop()
        {
            Profiling::EndScope(open.back().scope);
            open.pop_back();
        }

        void CloseTo(const std::size_t count)
        {
            while (open.size() > count)
            {
                const ScriptScope &left = open.back();
                static std::set<Profiling::NameId> said;
                if (!left.measure && said.insert(left.name).second)
                {
                    Logger::Warn("A Profiler.Begin had no Profiler.End before its callback ended (an error, an early return or "
                                 "a yield between them?): its scope ends with the callback. Profiler.Measure ends its own.");
                }
                Pop();
            }
        }

        Profiling::NameId NameOf(const lua_Debug &info, const std::string_view label)
        {
            // By the addresses of the chunk's name and of the label, which cost no text, and the texts compared before they
            // are believed: a reloaded file may get the address of another one
            struct Known
            {
                std::string source;
                std::string label;
                Profiling::NameId name = 0;
            };
            static std::map<std::tuple<const char *, int, const char *>, Known> known;
            Known &entry = known[{info.source, info.linedefined, label.data()}];
            if (entry.name == 0 || entry.source != info.source || entry.label != label)
            {
                entry.source = info.source;
                entry.label = label;
                const bool file = entry.source.starts_with("res://");
                entry.name = Profiling::RegisterName(Profiling::Category::Script, label,
                                                     file ? std::format("{}:{}", entry.source, info.linedefined)
                                                          : std::string());
            }
            return entry.name;
        }
    }

    void Sample(lua_State *L, lua_Debug *info)
    {
        if (lua_getinfo(L, "Snl", info) == 0)
        {
            return;
        }
        // As in NameOf, but whatever the function is called by: the first name seen for it stays
        struct Known
        {
            std::string source;
            Profiling::NameId name = 0;
        };
        static std::map<std::pair<const char *, int>, Known> known;
        Known &entry = known[{info->source, info->linedefined}];
        if (entry.name == 0 || entry.source != info->source)
        {
            entry.source = info->source;
            const std::string_view name = info->name != nullptr                       ? info->name
                                          : std::string_view(info->what) == "main" ? "main chunk"
                                                                                      : "function";
            entry.name = Profiling::RegisterName(Profiling::Category::Script, name,
                                                 entry.source.starts_with("res://")
                                                     ? std::format("{}:{}", entry.source, info->linedefined)
                                                     : std::string());
        }
        Profiling::Sample(entry.name, static_cast<std::uint32_t>(std::max(info->currentline, 0)));
    }

    Profiling::NameId NameOfFunction(lua_State *L, const int index, const std::string_view label)
    {
        lua_Debug info{};
        lua_pushvalue(L, index);
        if (lua_getinfo(L, ">S", &info) == 0)
        {
            return 0;
        }
        return NameOf(info, label);
    }

    Profiling::NameId NameOfCoroutine(lua_State *thread)
    {
        static constexpr std::string_view label = "coroutine";
        if (lua_status(thread) == LUA_OK)
        {
            // Not begun: its function lies under its arguments
            return lua_gettop(thread) > 0 && lua_isfunction(thread, 1) && lua_checkstack(thread, 1) != 0
                       ? NameOfFunction(thread, 1, label)
                       : 0;
        }
        lua_Debug info{};
        int level = 0;
        while (lua_getstack(thread, level, &info) != 0)
        {
            ++level;
        }
        return level > 0 && lua_getstack(thread, level - 1, &info) != 0 && lua_getinfo(thread, "S", &info) != 0
                   ? NameOf(info, label)
                   : 0;
    }

    void Begin(const Profiling::NameId name) { Push(name, false); }

    void End()
    {
        if (open.size() <= entryBase)
        {
            static bool said = false;
            if (!said)
            {
                said = true;
                Logger::Warn("Profiler.End was called without a Profiler.Begin in the same callback; it does nothing");
            }
            return;
        }
        Pop();
    }

    void BeginMeasure(const Profiling::NameId name) { Push(name, true); }

    void EndMeasure()
    {
        std::size_t at = open.size();
        while (at > entryBase && !open[at - 1].measure)
        {
            --at;
        }
        if (at > entryBase)
        {
            CloseTo(at); // what its function left open
            Pop();
        }
    }

    Entry Enter()
    {
        const Entry entry{open.size(), entryBase};
        entryBase = entry.open;
        return entry;
    }

    void Leave(const Entry &entry)
    {
        CloseTo(entry.open);
        entryBase = entry.outerBase;
    }
}

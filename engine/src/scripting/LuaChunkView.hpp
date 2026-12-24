#pragma once

// What a Lua entity system gets (docs/entities.html#lua-systems): a chunk's arrays as Lua tables. Not an engine header.
//
// An array is a plain table, filled the first time the system touches it in a chunk and, when the system writes the
// component, copied back after it. Measured on 100,000 entities that move (x, y and z of two components), this takes about
// half the time of a userdata with __index and __newindex: a table access is a VM instruction, a metamethod a C call.
// The tables are kept from chunk to chunk.

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <sol/sol.hpp>

#include "engine/ecs/Entities.hpp"

namespace N2Engine::Scripting
{
    class LuaChunkView
    {
    public:
        struct Component
        {
            std::string name; ///< as the system names it: chunk[name]
            ECS::ComponentId type;
            bool write = false;
        };

        /// Makes the tables. False with the reason when Lua has no memory for them.
        [[nodiscard]] bool Make(lua_State *L, const std::vector<Component> &components, std::string &error);
        /// Forgets the tables; `L` must still be open
        void Release();
        ~LuaChunkView() { Release(); }
        LuaChunkView() = default;
        LuaChunkView(const LuaChunkView &) = delete;
        LuaChunkView &operator=(const LuaChunkView &) = delete;

        /// Calls the function at the top of the stack as update(chunk, dt), pops it, and writes the arrays back; an error in the
        /// function writes nothing. When it fails: false, with the Lua error value left on the stack and lua_pcall's code in `status`.
        [[nodiscard]] bool Run(const ECS::ChunkView &chunk, int &status);

    private:
        /// One Lua array: a number of each entity
        struct Array
        {
            std::uint32_t node = 0;   // the table it is in: 0 the chunk, else _nodes
            std::string key;          // its name there
            std::string label;        // "Position.x", for errors
            std::uint32_t column = 0; // which component; kHandles for the entities
            std::size_t offset = 0;   // in the component
            ECS::FieldKind kind = ECS::FieldKind::Float; // Bool, Int, Float or Entity
            bool write = false;
            bool touched = false; // in this chunk
            int filled = 0;       // how many elements its table has
        };
        static constexpr std::uint32_t kHandles = 0xFFFFFFFFu;

        lua_State *_L = nullptr;
        int _tables = LUA_NOREF; // a table of tables: the nodes, then the arrays
        std::vector<Component> _components;
        std::vector<std::size_t> _strides; // of the components
        /// A table that arrays or other nodes are in; 0 is the chunk's
        struct Node
        {
            std::string name;  // for errors
            std::string key{}; // in its parent
            std::size_t parent = 0;
        };
        std::vector<Node> _nodes;
        std::vector<std::pair<std::uint32_t, std::string>> _assets; // fields without an array, by node: for the error
        std::vector<Array> _arrays;
        const ECS::ChunkView *_chunk = nullptr; // while Run runs
        std::string _error; // a command's, which a Lua error could not free if it were a local
        std::vector<const std::byte *> _columns;

        [[nodiscard]] const std::byte *At(const Array &array) const;
        // With an `L`: the state that asks, which is a coroutine's when the system uses the chunk in one
        void PushTable(lua_State *L, std::size_t index) const; // of _tables
        [[nodiscard]] Array *Find(std::uint32_t node, const char *key);
        void Fill(lua_State *L, Array &array);
        void WriteBack(const Array &array);
        void CheckUnchanged(const Array &array);

        static LuaChunkView &Self(lua_State *L);
        static int MakeTables(lua_State *L);
        static int Body(lua_State *L);
        static int Index(lua_State *L);
        static int NewIndex(lua_State *L);
        /// One of the four commands: `work` returns an error's text or nothing
        template <typename Work>
        static int Command(lua_State *L, const char *name, const Work &work);
        /// Does it; false with the reason in _error
        template <typename Work>
        bool Try(const Work &work);
        static int Create(lua_State *L);
        static int Destroy(lua_State *L);
        static int Set(lua_State *L);
        static int Remove(lua_State *L);
    };
}

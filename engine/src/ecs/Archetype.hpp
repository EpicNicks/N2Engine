#pragma once

// How an entity store lays its entities out: shared by Entities.cpp and EntitiesSnapshot.cpp

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <vector>

#include "engine/ecs/Entities.hpp"

namespace N2Engine::ECS
{
    // A cache line: two chunks, which two threads write, never share one
    inline constexpr std::size_t kChunkAlignment = 64;

    struct ChunkDeleter
    {
        void operator()(std::byte *memory) const { ::operator delete[](memory, std::align_val_t{kChunkAlignment}); }
    };
    using ChunkMemory = std::unique_ptr<std::byte[], ChunkDeleter>;

    constexpr std::size_t AlignUp(const std::size_t value, const std::size_t alignment)
    {
        return (value + alignment - 1) / alignment * alignment;
    }

    // How many entities with these components a chunk holds. The order of the types does not matter.
    struct ChunkLayout
    {
        std::size_t rowBytes = sizeof(Entity);
        std::size_t chunkBytes = 0;
        std::size_t rowsPerChunk = 0;

        explicit ChunkLayout(const std::vector<ComponentId> &types)
        {
            for (const ComponentId type : types)
            {
                rowBytes += ComponentTypes::Get(type).size;
            }
            // Room for aligning each array's start; at least one row, however large
            const std::size_t slack = types.size() * ComponentTypes::kMaxAlignment;
            chunkBytes = std::max(Entities::kChunkBytes, AlignUp(rowBytes + slack, kChunkAlignment));
            rowsPerChunk = (chunkBytes - slack) / rowBytes;
        }
    };

    // The entities of one group that have exactly one set of components. Rows are packed: every chunk but the last is full.
    struct Entities::Archetype
    {
        struct Column
        {
            ComponentId type;
            std::size_t size = 0;
            std::size_t offset = 0; // of its array in a chunk; the handles' array is at 0
        };

        std::uint32_t group = kNoGroup;
        std::vector<ComponentId> types; // sorted
        std::vector<Column> columns;    // as types
        std::size_t rowsPerChunk = 0;
        std::size_t chunkBytes = 0;
        std::vector<ChunkMemory> chunks;
        std::size_t rows = 0;

        Archetype(const std::uint32_t ofGroup, std::vector<ComponentId> of) : group(ofGroup), types(std::move(of))
        {
            const ChunkLayout layout(types);
            chunkBytes = layout.chunkBytes;
            rowsPerChunk = layout.rowsPerChunk;
            std::size_t offset = sizeof(Entity) * rowsPerChunk;
            for (const ComponentId type : types)
            {
                offset = AlignUp(offset, ComponentTypes::kMaxAlignment);
                const std::size_t size = ComponentTypes::Get(type).size;
                columns.push_back({type, size, offset});
                offset += size * rowsPerChunk;
            }
        }

        [[nodiscard]] const Column *Find(const ComponentId type) const
        {
            const auto it = std::ranges::lower_bound(types, type);
            return it != types.end() && *it == type ? &columns[static_cast<std::size_t>(it - types.begin())] : nullptr;
        }
        [[nodiscard]] Entity *Handles(const std::size_t chunk) const
        {
            return reinterpret_cast<Entity *>(chunks[chunk].get());
        }
        [[nodiscard]] Entity &HandleAt(const std::size_t row) const
        {
            return Handles(row / rowsPerChunk)[row % rowsPerChunk];
        }
        [[nodiscard]] std::byte *At(const Column &column, const std::size_t row) const
        {
            return chunks[row / rowsPerChunk].get() + column.offset + row % rowsPerChunk * column.size;
        }
        [[nodiscard]] std::size_t UsedChunks() const { return (rows + rowsPerChunk - 1) / rowsPerChunk; }
        [[nodiscard]] std::size_t RowsIn(const std::size_t chunk) const
        {
            return std::min(rowsPerChunk, rows - chunk * rowsPerChunk);
        }

        void AddChunk()
        {
            // Zeroed: bytes between fields are never what the memory held before
            ChunkMemory memory(static_cast<std::byte *>(::operator new[](chunkBytes, std::align_val_t{kChunkAlignment})));
            std::memset(memory.get(), 0, chunkBytes);
            chunks.push_back(std::move(memory));
        }

        // Makes room for one more row and gives its number. Its components are not written.
        std::size_t AddRow(const Entity entity)
        {
            if (rows == chunks.size() * rowsPerChunk)
            {
                AddChunk();
            }
            const std::size_t row = rows++;
            ::new (static_cast<void *>(&HandleAt(row))) Entity(entity);
            return row;
        }
    };
}

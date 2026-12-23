// Entities::Save, Restore and HashSimulatedState: an entity store in rollback snapshots and in the state hash
// (docs/entities.html#rollback).

#include "engine/ecs/EntitiesSnapshot.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <iterator>
#include <set>
#include <string_view>
#include <utility>

#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"

#include "Archetype.hpp"

namespace N2Engine::ECS
{
    namespace
    {
        // Chunks given to a thread at a time: 128 KiB, which is worth waking one for
        constexpr std::size_t kChunksAtOnce = 8;

        bool SameLayout(const ComponentDesc &a, const ComponentDesc &b)
        {
            return a.size == b.size && a.alignment == b.alignment &&
                   std::ranges::equal(a.fields, b.fields, [](const FieldDesc &x, const FieldDesc &y)
                                      { return x.name == y.name && x.kind == y.kind && x.offset == y.offset; });
        }

        // Eight bytes at a time. Every machine the engine runs on is little-endian, so equal bytes give equal hashes.
        class Hasher
        {
        public:
            void Word(const std::uint64_t word)
            {
                _hash = (_hash ^ word) * 0x9E3779B97F4A7C15ull;
                _hash ^= _hash >> 32;
            }
            void Bytes(const void *data, std::size_t size)
            {
                const auto *at = static_cast<const std::byte *>(data);
                for (; size >= sizeof(std::uint64_t); size -= sizeof(std::uint64_t), at += sizeof(std::uint64_t))
                {
                    std::uint64_t word;
                    std::memcpy(&word, at, sizeof(word));
                    Word(word);
                }
                if (size > 0)
                {
                    std::uint64_t word = 0;
                    std::memcpy(&word, at, size);
                    Word(word);
                }
            }
            void Text(const std::string_view text)
            {
                Word(text.size());
                Bytes(text.data(), text.size());
            }
            [[nodiscard]] std::uint64_t Result() const { return _hash; }

        private:
            std::uint64_t _hash = 0xCBF29CE484222325ull;
        };

        struct ByteRange
        {
            std::size_t begin;
            std::size_t end;
        };

        // The parts of a component that its fields fill, those that touch as one
        std::vector<ByteRange> FieldRanges(const ComponentDesc &desc)
        {
            std::vector<ByteRange> ranges;
            for (const FieldDesc &field : desc.fields)
            {
                ranges.push_back({field.offset, field.offset + FieldSize(field.kind)});
            }
            std::ranges::sort(ranges, {}, &ByteRange::begin);
            std::vector<ByteRange> merged;
            for (const ByteRange &range : ranges)
            {
                if (!merged.empty() && merged.back().end == range.begin)
                {
                    merged.back().end = range.end;
                }
                else
                {
                    merged.push_back(range);
                }
            }
            return merged;
        }

        // The types of a snapshot as this process knows them
        std::expected<std::vector<ComponentId>, std::string> FindTypes(const std::vector<ComponentDesc> &described)
        {
            std::vector<ComponentId> found;
            for (const ComponentDesc &desc : described)
            {
                const ComponentId type = ComponentTypes::Find(desc.name);
                if (!type.IsValid())
                {
                    return std::unexpected(std::format("there is no entity component '{}' here (a native plugin or a Lua script "
                                                       "that the other machine has is missing)", desc.name));
                }
                if (!SameLayout(desc, ComponentTypes::Get(type)))
                {
                    return std::unexpected(std::format("the entity component '{}' has other fields here than on the other "
                                                       "machine", desc.name));
                }
                found.push_back(type);
            }
            return found;
        }

        // Whether a snapshot from elsewhere is one that a store could have made. `kinds`: with this process's types.
        std::expected<void, std::string> Check(const EntitiesSnapshot &from, const std::vector<EntitiesSnapshot::Kind> &kinds)
        {
            const auto refuse = [](const char *why)
            { return std::unexpected(std::format("the snapshot's entities are damaged: {}", why)); };
            if (from.groups.empty() || from.groups[0].serial == 0)
            {
                return refuse("the group of the entities that have none is missing");
            }
            std::size_t rows = 0;
            std::size_t bytes = 0;
            std::set<std::pair<std::uint32_t, std::vector<ComponentId>>> seen;
            for (const EntitiesSnapshot::Kind &kind : kinds)
            {
                std::vector<ComponentId> sorted = kind.types;
                std::ranges::sort(sorted);
                if (std::ranges::adjacent_find(sorted) != sorted.end() || !seen.emplace(kind.group, std::move(sorted)).second)
                {
                    return refuse("a set of components is there twice, or a component is twice in one");
                }
                if (kind.group >= from.groups.size() || (kind.rows > 0 && from.groups[kind.group].serial == 0))
                {
                    return refuse("entities belong to a group that is not there");
                }
                if (kind.rows > from.generations.size() - rows)
                {
                    return refuse("there are more entities than slots");
                }
                rows += kind.rows;
                bytes += kind.rows * ChunkLayout(kind.types).rowBytes;
            }
            if (bytes != from.bytes.size())
            {
                return refuse("their size is not what their components take");
            }

            std::vector<bool> used(from.generations.size());
            const auto take = [&](const std::uint32_t slot)
            {
                if (slot >= used.size() || used[slot] || from.generations[slot] == 0)
                {
                    return false;
                }
                used[slot] = true;
                return true;
            };
            const std::byte *at = from.bytes.data();
            for (const EntitiesSnapshot::Kind &kind : kinds)
            {
                const std::size_t perChunk = ChunkLayout(kind.types).rowsPerChunk;
                for (std::size_t first = 0; first < kind.rows; first += perChunk)
                {
                    const std::size_t count = std::min(perChunk, kind.rows - first);
                    for (std::size_t row = 0; row < count; ++row)
                    {
                        Entity entity;
                        std::memcpy(&entity, at + row * sizeof(Entity), sizeof(Entity));
                        if (!take(entity.slot) || entity.generation != from.generations[entity.slot])
                        {
                            return refuse("two entities have one slot, or one has a handle that its slot does not");
                        }
                    }
                    at += count * sizeof(Entity);
                    for (const ComponentId type : kind.types)
                    {
                        const ComponentDesc &desc = ComponentTypes::Get(type);
                        for (const FieldDesc &field : desc.fields)
                        {
                            for (std::size_t row = 0; field.kind == FieldKind::Bool && row < count; ++row)
                            {
                                if (std::to_integer<int>(at[row * desc.size + field.offset]) > 1)
                                {
                                    return refuse("a yes-or-no field is neither");
                                }
                            }
                        }
                        at += count * desc.size;
                    }
                }
            }
            if (!std::ranges::all_of(from.freeSlots, take))
            {
                return refuse("a free slot is in use, or is free twice");
            }
            for (std::size_t slot = 0; slot < used.size(); ++slot)
            {
                if (!used[slot] && from.generations[slot] != 0)
                {
                    return refuse("a slot is neither in use nor free");
                }
            }
            return {};
        }
    }

    void Entities::Save(EntitiesSnapshot &out, Jobs::WorkerPool &pool) const
    {
        CheckNotRunning();
        out.describesTypes = false;
        out.types.clear();

        struct Piece
        {
            const Archetype *archetype;
            std::size_t chunk;
            std::size_t offset;
        };
        std::vector<Piece> pieces;
        std::size_t bytes = 0;
        out.kinds.resize(_archetypes.size());
        for (std::size_t i = 0; i < _archetypes.size(); ++i)
        {
            const Archetype &archetype = *_archetypes[i];
            out.kinds[i].group = archetype.group;
            out.kinds[i].types = archetype.types;
            out.kinds[i].rows = archetype.rows;
            const std::size_t rowBytes = ChunkLayout(archetype.types).rowBytes;
            for (std::size_t chunk = 0; chunk < archetype.UsedChunks(); ++chunk)
            {
                pieces.push_back({&archetype, chunk, bytes});
                bytes += archetype.RowsIn(chunk) * rowBytes;
            }
        }
        out.bytes.resize(bytes);
        pool.ParallelFor(pieces.size(), kChunksAtOnce, [&](const Jobs::JobRange &range)
        {
            for (std::size_t i = range.begin; i < range.end; ++i)
            {
                const auto &[archetype, chunk, offset] = pieces[i];
                const std::size_t rows = archetype->RowsIn(chunk);
                std::byte *to = out.bytes.data() + offset;
                std::memcpy(to, archetype->Handles(chunk), rows * sizeof(Entity));
                to += rows * sizeof(Entity);
                for (const Archetype::Column &column : archetype->columns)
                {
                    std::memcpy(to, archetype->chunks[chunk].get() + column.offset, rows * column.size);
                    to += rows * column.size;
                }
            }
        });

        out.generations.resize(_slots.size());
        std::ranges::transform(_slots, out.generations.begin(), &Slot::generation);
        out.freeSlots = _freeSlots;
        out.groups.clear();
        std::ranges::transform(_groups, std::back_inserter(out.groups), [](const Group &group)
                               { return EntitiesSnapshot::Group{group.serial, group.counter}; });
    }

    std::expected<void, std::string> Entities::Restore(const EntitiesSnapshot &from, const bool foreign, Jobs::WorkerPool &pool)
    {
        CheckNotRunning();
        const std::vector<EntitiesSnapshot::Kind> *kinds = &from.kinds;
        std::vector<EntitiesSnapshot::Kind> translated;
        if (from.describesTypes)
        {
            const auto found = FindTypes(from.types);
            if (!found)
            {
                return std::unexpected(found.error());
            }
            translated = from.kinds;
            for (EntitiesSnapshot::Kind &kind : translated)
            {
                for (ComponentId &type : kind.types)
                {
                    if (type.index >= found->size())
                    {
                        return std::unexpected(std::string("the snapshot's entities are damaged: a component has no description"));
                    }
                    type = (*found)[type.index];
                }
            }
            kinds = &translated;
        }
        if (foreign)
        {
            if (auto checked = Check(from, *kinds); !checked)
            {
                return checked;
            }
        }

        // The archetypes, those that are the same already with their memory
        bool sameSets = _archetypes.size() == kinds->size();
        _archetypes.resize(kinds->size());
        struct Piece
        {
            std::uint32_t archetype;
            std::size_t chunk;
            const std::byte *from;
        };
        std::vector<Piece> pieces;
        std::vector<std::vector<const Archetype::Column *>> columns(kinds->size()); // in the snapshot's order
        const std::byte *at = from.bytes.data();
        _count = 0;
        for (std::size_t i = 0; i < kinds->size(); ++i)
        {
            const EntitiesSnapshot::Kind &kind = (*kinds)[i];
            std::vector<ComponentId> sorted = kind.types;
            std::ranges::sort(sorted);
            if (_archetypes[i] == nullptr || _archetypes[i]->group != kind.group || _archetypes[i]->types != sorted)
            {
                _archetypes[i] = std::make_unique<Archetype>(kind.group, std::move(sorted));
                sameSets = false;
            }
            Archetype &archetype = *_archetypes[i];
            for (const ComponentId type : kind.types)
            {
                columns[i].push_back(archetype.Find(type));
            }
            archetype.rows = kind.rows;
            _count += kind.rows;
            while (archetype.chunks.size() < archetype.UsedChunks())
            {
                archetype.AddChunk();
            }
            archetype.chunks.resize(std::min(archetype.chunks.size(), archetype.UsedChunks() + 1));
            const std::size_t rowBytes = ChunkLayout(kind.types).rowBytes;
            for (std::size_t chunk = 0; chunk < archetype.UsedChunks(); ++chunk)
            {
                pieces.push_back({static_cast<std::uint32_t>(i), chunk, at});
                at += archetype.RowsIn(chunk) * rowBytes;
            }
        }
        if (!sameSets)
        {
            _byTypes.clear();
            for (std::uint32_t i = 0; i < _archetypes.size(); ++i)
            {
                _byTypes.emplace(std::pair(_archetypes[i]->group, _archetypes[i]->types), i);
            }
        }

        _slots.resize(from.generations.size());
        std::ranges::transform(from.generations, _slots.begin(),
                               [](const std::uint32_t generation) { return Slot{.generation = generation}; });
        _freeSlots = from.freeSlots;
        // Each entity is in one chunk, so no two threads write the same slot
        pool.ParallelFor(pieces.size(), kChunksAtOnce, [&](const Jobs::JobRange &range)
        {
            for (std::size_t i = range.begin; i < range.end; ++i)
            {
                const Piece &piece = pieces[i];
                const Archetype &archetype = *_archetypes[piece.archetype];
                const std::size_t rows = archetype.RowsIn(piece.chunk);
                const std::byte *source = piece.from;
                Entity *const handles = archetype.Handles(piece.chunk);
                std::memcpy(handles, source, rows * sizeof(Entity));
                source += rows * sizeof(Entity);
                for (const Archetype::Column *column : columns[piece.archetype])
                {
                    std::memcpy(archetype.chunks[piece.chunk].get() + column->offset, source, rows * column->size);
                    source += rows * column->size;
                }
                for (std::size_t row = 0; row < rows; ++row)
                {
                    Slot &slot = _slots[handles[row].slot];
                    slot.archetype = piece.archetype;
                    slot.row = piece.chunk * archetype.rowsPerChunk + row;
                }
            }
        });

        _groups.clear();
        for (const EntitiesSnapshot::Group &group : from.groups)
        {
            const bool taken = group.serial != 0;
            _groups.push_back({.serial = foreign && taken ? _nextSerial++ : group.serial, .counter = group.counter});
        }
        return {};
    }

    void Entities::StartOver()
    {
        CheckNotRunning();
        _archetypes.clear();
        _byTypes.clear();
        _slots.clear();
        _freeSlots.clear();
        _count = 0;
        // (_nextSerial goes on: whoever held a group is without one)
        _groups.assign(1, Group{.serial = _nextSerial++});
    }

    std::optional<std::uint64_t> Entities::HashSimulatedState(Jobs::WorkerPool &pool) const
    {
        CheckNotRunning();
        if (_archetypes.empty() && _slots.empty() && _groups.size() == 1)
        {
            return std::nullopt;
        }
        std::set<ComponentId> onlySeen;
        for (const EntitySystem &system : _systems)
        {
            if (system.stage == SystemStage::Frame)
            {
                onlySeen.insert(system.writes.begin(), system.writes.end());
            }
        }
        for (const EntitySystem &system : _systems)
        {
            if (system.stage == SystemStage::Fixed)
            {
                for (const auto *list : {&system.writes, &system.reads, &system.without})
                {
                    for (const ComponentId type : *list)
                    {
                        onlySeen.erase(type);
                    }
                }
                // Those of AttachSystem, which every store has, decide nothing until there is something to attach
                if (!system.optional.empty() && HasWork(system))
                {
                    for (const ComponentId type : system.optional)
                    {
                        onlySeen.erase(type);
                    }
                }
            }
        }

        struct HashedColumn
        {
            const Archetype::Column *column;
            std::vector<ByteRange> ranges;
        };
        struct Piece
        {
            std::size_t archetype;
            std::size_t chunk;
        };
        Hasher all;
        std::vector<Piece> pieces;
        std::vector<std::vector<HashedColumn>> columns(_archetypes.size());
        for (std::size_t i = 0; i < _archetypes.size(); ++i)
        {
            // By name: the ids, and so the order in memory, differ from process to process
            const Archetype &archetype = *_archetypes[i];
            std::vector<std::pair<const ComponentDesc *, const Archetype::Column *>> named;
            for (const Archetype::Column &column : archetype.columns)
            {
                named.emplace_back(&ComponentTypes::Get(column.type), &column);
            }
            std::ranges::stable_sort(named, {}, [](const auto &entry) -> const std::string & { return entry.first->name; });
            all.Word(archetype.group);
            all.Word(archetype.rows);
            all.Word(named.size());
            for (const auto &[desc, column] : named)
            {
                all.Text(desc->name);
                if (!onlySeen.contains(column->type))
                {
                    columns[i].push_back({column, FieldRanges(*desc)});
                }
            }
            for (std::size_t chunk = 0; chunk < archetype.UsedChunks(); ++chunk)
            {
                pieces.push_back({i, chunk});
            }
        }

        std::vector<std::uint64_t> hashes(pieces.size());
        pool.ParallelFor(pieces.size(), kChunksAtOnce, [&](const Jobs::JobRange &range)
        {
            for (std::size_t i = range.begin; i < range.end; ++i)
            {
                const auto &[index, chunk] = pieces[i];
                const Archetype &archetype = *_archetypes[index];
                const std::size_t rows = archetype.RowsIn(chunk);
                Hasher hasher;
                hasher.Bytes(archetype.Handles(chunk), rows * sizeof(Entity));
                for (const auto &[column, ranges] : columns[index])
                {
                    const std::byte *data = archetype.chunks[chunk].get() + column->offset;
                    if (ranges.size() == 1 && ranges[0].begin == 0 && ranges[0].end == column->size)
                    {
                        hasher.Bytes(data, rows * column->size);
                        continue;
                    }
                    for (std::size_t row = 0; row < rows; ++row)
                    {
                        for (const ByteRange &part : ranges)
                        {
                            hasher.Bytes(data + row * column->size + part.begin, part.end - part.begin);
                        }
                    }
                }
                hashes[i] = hasher.Result();
            }
        });
        for (const std::uint64_t hash : hashes)
        {
            all.Word(hash);
        }
        for (const Slot &slot : _slots)
        {
            all.Word(slot.generation);
        }
        all.Bytes(_freeSlots.data(), _freeSlots.size() * sizeof(std::uint32_t));
        for (const Group &group : _groups)
        {
            all.Word(group.serial != 0 ? 1 : 0);
            all.Word(group.counter);
        }
        return all.Result();
    }

    std::vector<std::string> Entities::FrameWritesOfTickState() const
    {
        std::vector<std::string> found;
        for (const EntitySystem &frame : _systems)
        {
            if (frame.stage != SystemStage::Frame)
            {
                continue;
            }
            for (const ComponentId type : frame.writes)
            {
                const auto user = std::ranges::find_if(_systems, [this, type](const EntitySystem &system)
                {
                    return system.stage == SystemStage::Fixed &&
                           (std::ranges::count(system.writes, type) > 0 || std::ranges::count(system.reads, type) > 0 ||
                            (std::ranges::count(system.optional, type) > 0 && HasWork(system)));
                });
                if (user != _systems.end())
                {
                    found.push_back(std::format("the frame system {} writes {}, which the fixed system {} uses", frame.name,
                                                ComponentTypes::Get(type).name, user->name));
                }
            }
        }
        return found;
    }
}

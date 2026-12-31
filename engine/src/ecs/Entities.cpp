#include "engine/ecs/Entities.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <stdexcept>
#include <utility>

#include <profiler/Profiler.hpp>

#include "engine/Logger.hpp"
#include "engine/jobs/WorkerPool.hpp"

#include "Archetype.hpp"

namespace N2Engine::ECS
{
    namespace
    {
        void CheckSize(const ComponentId type, const std::span<const std::byte> value)
        {
            if (const ComponentDesc &desc = ComponentTypes::Get(type); value.size() != desc.size)
            {
                throw std::invalid_argument(std::format("entity component '{}' has {} bytes, not {}", desc.name, desc.size,
                                                        value.size()));
            }
        }
    }

    // ===== EntityTemplate and EntityCommands =====

    EntityTemplate &EntityTemplate::With(const ComponentId type)
    {
        return With(type, ComponentTypes::Get(type).defaults);
    }

    EntityTemplate &EntityTemplate::With(const ComponentId type, const std::span<const std::byte> value)
    {
        CheckSize(type, value);
        _values[type].assign(value.begin(), value.end());
        return *this;
    }

    void EntityCommands::Create(const EntityTemplate &with, const std::size_t count)
    {
        if (count > 0)
        {
            _commands.push_back({Action::Create, {}, {}, _templates.size(), count});
            _templates.push_back(with);
        }
    }

    void EntityCommands::Destroy(const Entity entity)
    {
        _commands.push_back({Action::Destroy, entity, {}, 0, 0});
    }

    void EntityCommands::Set(const Entity entity, const ComponentId type, const std::span<const std::byte> value)
    {
        CheckSize(type, value);
        _commands.push_back({Action::Set, entity, type, _bytes.size(), value.size()});
        _bytes.insert(_bytes.end(), value.begin(), value.end());
    }

    void EntityCommands::Remove(const Entity entity, const ComponentId type)
    {
        _commands.push_back({Action::Remove, entity, type, 0, 0});
    }

    void EntityCommands::Clear()
    {
        _commands.clear();
        _bytes.clear();
        _templates.clear();
    }

    // ===== ChunkView =====

    void *ChunkView::Column(const ComponentId type, const bool write) const
    {
        for (const ColumnRef &column : _columns)
        {
            if (column.type == type)
            {
                if (write && !column.writable)
                {
                    throw std::logic_error(std::format("entity system '{}' writes '{}', which it only says it reads", _system,
                                                       ComponentTypes::Get(type).name));
                }
                return column.data;
            }
        }
        throw std::logic_error(std::format("entity system '{}' uses '{}', which it does not name", _system,
                                           ComponentTypes::Get(type).name));
    }

    const void *ChunkView::Find(const ComponentId type) const
    {
        const auto found = std::ranges::find(_columns, type, &ColumnRef::type);
        return found != _columns.end() ? found->data : nullptr;
    }

    // ===== The store =====

    Entities::Entities() = default;
    Entities::~Entities() = default;

    void Entities::CheckNotRunning() const
    {
        if (_running)
        {
            throw std::logic_error("the entity store cannot be changed while a system runs: use the chunk's Commands()");
        }
    }

    void Entities::CheckMayChange() const
    {
        CheckNotRunning();
        if (!_open)
        {
            throw std::logic_error("in a lockstep or rollback session entities can only be changed in a tick (OnFixedUpdate, "
                                   "a fixed system), not between ticks (OnUpdate, a frame system)");
        }
    }

    std::uint32_t Entities::ArchetypeOf(const std::uint32_t group, const std::vector<ComponentId> &types)
    {
        std::pair key(group, types);
        if (const auto it = _byTypes.find(key); it != _byTypes.end())
        {
            return it->second;
        }
        const auto index = static_cast<std::uint32_t>(_archetypes.size());
        _archetypes.push_back(std::make_unique<Archetype>(group, types));
        _byTypes.emplace(std::move(key), index);
        return index;
    }

    const Entities::Slot *Entities::Find(const Entity entity) const
    {
        if (entity.slot >= _slots.size())
        {
            return nullptr;
        }
        const Slot &slot = _slots[entity.slot];
        return slot.generation == entity.generation && slot.archetype != kNone ? &slot : nullptr;
    }

    Entity Entities::TakeSlot()
    {
        if (!_freeSlots.empty())
        {
            const std::uint32_t slot = _freeSlots.back();
            _freeSlots.pop_back();
            return {slot, _slots[slot].generation};
        }
        if (_slots.size() >= kNone)
        {
            throw std::length_error("too many entities");
        }
        _slots.emplace_back();
        return {static_cast<std::uint32_t>(_slots.size() - 1), _slots.back().generation};
    }

    Entity Entities::Create(const EntityTemplate &with)
    {
        std::vector<Entity> created;
        Create(with, 1, &created);
        return created.front();
    }

    void Entities::Create(const EntityTemplate &with, const std::size_t count, std::vector<Entity> *created,
                          const std::uint32_t group)
    {
        CheckMayChange();
        if (group >= _groups.size() || _groups[group].serial == 0)
        {
            throw std::invalid_argument("no such group of entities");
        }
        std::vector<ComponentId> types;
        std::vector<const std::byte *> values;
        for (const auto &[type, value] : with.Values())
        {
            types.push_back(type);
            values.push_back(value.data());
        }
        const std::uint32_t index = ArchetypeOf(group, types);
        Archetype &archetype = *_archetypes[index];
        for (std::size_t i = 0; i < count; ++i)
        {
            const Entity entity = TakeSlot();
            const std::size_t row = archetype.AddRow(entity);
            for (std::size_t c = 0; c < archetype.columns.size(); ++c)
            {
                std::memcpy(archetype.At(archetype.columns[c], row), values[c], archetype.columns[c].size);
            }
            _slots[entity.slot].archetype = index;
            _slots[entity.slot].row = row;
            ++_count;
            if (created != nullptr)
            {
                created->push_back(entity);
            }
        }
    }

    void Entities::RemoveRow(const std::uint32_t archetypeIndex, const std::size_t row)
    {
        // The last row takes its place, so the arrays have no gaps
        Archetype &archetype = *_archetypes[archetypeIndex];
        const std::size_t last = archetype.rows - 1;
        if (row != last)
        {
            const Entity moved = archetype.HandleAt(last);
            archetype.HandleAt(row) = moved;
            for (const Archetype::Column &column : archetype.columns)
            {
                std::memcpy(archetype.At(column, row), archetype.At(column, last), column.size);
            }
            _slots[moved.slot].row = row;
        }
        --archetype.rows;
        // One empty chunk is kept, so a count that goes up and down over a chunk's edge does not allocate each time
        while (archetype.chunks.size() > archetype.UsedChunks() + 1)
        {
            archetype.chunks.pop_back();
        }
    }

    bool Entities::Destroy(const Entity entity)
    {
        CheckMayChange();
        const Slot *found = Find(entity);
        if (found == nullptr)
        {
            return false;
        }
        RemoveRow(found->archetype, found->row);
        Slot &slot = _slots[entity.slot];
        slot.archetype = kNone;
        --_count;
        // A slot whose generations are used up is retired, so no old handle can ever name a new entity
        if (++slot.generation != 0)
        {
            _freeSlots.push_back(entity.slot);
        }
        return true;
    }

    // The entities in the order they lie, so the slots are free in an order that only the calls decide
    void Entities::EmptyArchetype(Archetype &archetype)
    {
        for (std::size_t row = 0; row < archetype.rows; ++row)
        {
            const std::uint32_t index = archetype.HandleAt(row).slot;
            Slot &slot = _slots[index];
            slot.archetype = kNone;
            if (++slot.generation != 0)
            {
                _freeSlots.push_back(index);
            }
        }
        _count -= archetype.rows;
        archetype.rows = 0;
        archetype.chunks.clear();
    }

    std::uint32_t Entities::NewGroup()
    {
        CheckMayChange();
        auto free = std::ranges::find(_groups, std::uint64_t{0}, &Group::serial);
        if (free == _groups.end())
        {
            free = _groups.insert(_groups.end(), Group{});
        }
        *free = Group{.serial = _nextSerial++};
        return static_cast<std::uint32_t>(free - _groups.begin());
    }

    void Entities::ClearGroup(const std::uint32_t group)
    {
        CheckMayChange();
        for (const auto &archetype : _archetypes)
        {
            if (archetype->group == group)
            {
                EmptyArchetype(*archetype);
            }
        }
    }

    void Entities::DestroyGroup(const std::uint32_t group)
    {
        ClearGroup(group);
        // Its empty archetypes stay: the next group of that number starts with them
        if (group != kNoGroup && group < _groups.size())
        {
            _groups[group] = Group{};
        }
    }

    std::size_t Entities::CountIn(const std::uint32_t group) const
    {
        std::size_t count = 0;
        for (const auto &archetype : _archetypes)
        {
            count += archetype->group == group ? archetype->rows : 0;
        }
        return count;
    }

    std::uint32_t Entities::GroupOf(const Entity entity) const
    {
        const Slot *slot = Find(entity);
        return slot != nullptr ? _archetypes[slot->archetype]->group : kNoGroup;
    }

    std::vector<ChunkView> Entities::Chunks(const std::span<const ComponentId> reads,
                                            const std::span<const ComponentId> optional,
                                            const std::optional<std::uint32_t> group) const
    {
        std::vector<ChunkView> views;
        for (const auto &archetype : _archetypes)
        {
            if (archetype->rows == 0 || (group && archetype->group != *group) ||
                !std::ranges::all_of(reads, [&](const ComponentId type) { return archetype->Find(type) != nullptr; }))
            {
                continue;
            }
            for (std::size_t chunk = 0; chunk < archetype->UsedChunks(); ++chunk)
            {
                ChunkView &view = views.emplace_back();
                view._system = "Entities::Chunks";
                view._handles = {archetype->Handles(chunk), archetype->RowsIn(chunk)};
                for (const std::span<const ComponentId> list : {reads, optional})
                {
                    for (const ComponentId type : list)
                    {
                        if (const Archetype::Column *column = archetype->Find(type))
                        {
                            view._columns.push_back({type, archetype->chunks[chunk].get() + column->offset, false});
                        }
                    }
                }
            }
        }
        return views;
    }

    std::vector<Entity> Entities::With(const std::span<const ComponentId> types, const std::size_t most) const
    {
        std::vector<Entity> found;
        for (const ChunkView &chunk : Chunks(types))
        {
            const std::span<const Entity> handles = chunk.Handles().first(std::min(chunk.Count(), most - found.size()));
            found.insert(found.end(), handles.begin(), handles.end());
            if (found.size() == most)
            {
                break;
            }
        }
        return found;
    }

    std::vector<ComponentId> Entities::TypesOf(const Entity entity) const
    {
        const Slot *const slot = Find(entity);
        return slot != nullptr ? _archetypes[slot->archetype]->types : std::vector<ComponentId>{};
    }

    std::vector<Entities::ComponentSet> Entities::Sets() const
    {
        std::map<std::vector<ComponentId>, std::size_t> counts; // two groups can have the same set
        for (const auto &archetype : _archetypes)
        {
            if (archetype->rows > 0)
            {
                counts[archetype->types] += archetype->rows;
            }
        }
        std::vector<ComponentSet> sets;
        for (const auto &[types, count] : counts)
        {
            sets.push_back({types, count});
        }
        std::ranges::stable_sort(sets, std::ranges::greater{}, &ComponentSet::count);
        return sets;
    }

    std::size_t Entities::CountWith(const std::span<const ComponentId> types) const
    {
        std::size_t count = 0;
        for (const auto &archetype : _archetypes)
        {
            if (std::ranges::all_of(types, [&](const ComponentId type) { return archetype->Find(type) != nullptr; }))
            {
                count += archetype->rows;
            }
        }
        return count;
    }

    void Entities::Clear()
    {
        CheckMayChange();
        for (std::uint32_t i = 0; i < _slots.size(); ++i)
        {
            if (Slot &slot = _slots[i]; slot.archetype != kNone)
            {
                slot.archetype = kNone;
                if (++slot.generation != 0)
                {
                    _freeSlots.push_back(i);
                }
            }
        }
        _archetypes.clear();
        _byTypes.clear();
        _count = 0;
    }

    bool Entities::IsAlive(const Entity entity) const
    {
        return Find(entity) != nullptr;
    }

    std::size_t Entities::MemoryBytes() const
    {
        std::size_t bytes = 0;
        for (const auto &archetype : _archetypes)
        {
            bytes += archetype->chunks.size() * archetype->chunkBytes;
        }
        return bytes;
    }

    const void *Entities::Get(const Entity entity, const ComponentId type) const
    {
        const Slot *slot = Find(entity);
        if (slot == nullptr)
        {
            return nullptr;
        }
        const Archetype &archetype = *_archetypes[slot->archetype];
        const Archetype::Column *column = archetype.Find(type);
        return column == nullptr ? nullptr : archetype.At(*column, slot->row);
    }

    void *Entities::Get(const Entity entity, const ComponentId type)
    {
        return const_cast<void *>(std::as_const(*this).Get(entity, type));
    }

    bool Entities::Has(const Entity entity, const ComponentId type) const
    {
        return Get(entity, type) != nullptr;
    }

    void Entities::MoveTo(const Entity entity, const std::uint32_t archetypeIndex)
    {
        const Slot from = _slots[entity.slot];
        const Archetype &source = *_archetypes[from.archetype];
        Archetype &target = *_archetypes[archetypeIndex];
        const std::size_t row = target.AddRow(entity);
        for (const Archetype::Column &column : target.columns)
        {
            if (const Archetype::Column *old = source.Find(column.type))
            {
                std::memcpy(target.At(column, row), source.At(*old, from.row), column.size);
            }
        }
        RemoveRow(from.archetype, from.row);
        _slots[entity.slot].archetype = archetypeIndex;
        _slots[entity.slot].row = row;
    }

    bool Entities::Set(const Entity entity, const ComponentId type, const std::span<const std::byte> value)
    {
        CheckMayChange();
        CheckSize(type, value);
        const Slot *slot = Find(entity);
        if (slot == nullptr)
        {
            return false;
        }
        // A copy when it moves: the value may lie in this store, in a row that is about to go
        void *existing = Get(entity, type);
        if (existing != nullptr)
        {
            std::memmove(existing, value.data(), value.size());
            return true;
        }
        const std::vector<std::byte> copy(value.begin(), value.end());
        std::vector<ComponentId> types = _archetypes[slot->archetype]->types;
        types.insert(std::ranges::lower_bound(types, type), type);
        MoveTo(entity, ArchetypeOf(_archetypes[slot->archetype]->group, types));
        std::memcpy(Get(entity, type), copy.data(), copy.size());
        return true;
    }

    bool Entities::Remove(const Entity entity, const ComponentId type)
    {
        CheckMayChange();
        const Slot *slot = Find(entity);
        if (slot == nullptr || _archetypes[slot->archetype]->Find(type) == nullptr)
        {
            return false;
        }
        std::vector<ComponentId> types = _archetypes[slot->archetype]->types;
        std::erase(types, type);
        MoveTo(entity, ArchetypeOf(_archetypes[slot->archetype]->group, types));
        return true;
    }

    // ===== Systems =====

    void Entities::AddSystem(EntitySystem system)
    {
        CheckNotRunning();
        const auto refuse = [&system](const char *why)
        {
            throw std::invalid_argument(std::format("entity system '{}': {}", system.name, why));
        };
        if (system.name.empty())
        {
            refuse("it has no name");
        }
        if (!system.update)
        {
            refuse("it has no function");
        }
        if (system.writes.empty() && system.reads.empty())
        {
            refuse("it names no component");
        }
        if (std::ranges::count(_systems, system.name, &EntitySystem::name) > 0)
        {
            refuse("there is one of that name");
        }
        std::vector<ComponentId> all;
        for (const auto *list : {&system.writes, &system.reads, &system.without, &system.optional})
        {
            for (const ComponentId type : *list)
            {
                static_cast<void>(ComponentTypes::Get(type)); // throws for an unknown one
                all.push_back(type);
            }
        }
        std::ranges::sort(all);
        if (std::ranges::adjacent_find(all) != all.end())
        {
            refuse("it names a component twice");
        }
        const auto after = std::ranges::upper_bound(_systems, system.order, {}, &EntitySystem::order);
        _systems.insert(after, std::move(system));
    }

    bool Entities::RemoveSystem(const std::string_view name)
    {
        CheckNotRunning();
        return std::erase_if(_systems, [name](const EntitySystem &system) { return system.name == name; }) > 0;
    }

    std::vector<std::string> Entities::SystemNames(const SystemStage stage) const
    {
        std::vector<std::string> names;
        for (const EntitySystem &system : _systems)
        {
            if (system.stage == stage)
            {
                names.push_back(system.name);
            }
        }
        return names;
    }

    void Entities::Run(const SystemStage stage, const float deltaTime, Jobs::WorkerPool &pool)
    {
        CheckNotRunning();
        for (const EntitySystem &system : _systems)
        {
            if (system.stage == stage)
            {
                if (Profiling::IsRecording() && system.profilerName == 0)
                {
                    system.profilerName = Profiling::RegisterName(Profiling::Category::System, system.name, system.source);
                }
                const Profiling::NameId name = Profiling::IsRecording() ? system.profilerName : 0;
                const Profiling::Scope scope(name);
                const Jobs::LoopName loopName(name);
                RunSystem(system, deltaTime, pool);
            }
        }
    }

    bool Entities::Fits(const EntitySystem &system, const Archetype &archetype)
    {
        const auto has = [&archetype](const ComponentId type) { return archetype.Find(type) != nullptr; };
        return archetype.rows > 0 && std::ranges::all_of(system.writes, has) && std::ranges::all_of(system.reads, has) &&
               std::ranges::none_of(system.without, has);
    }

    bool Entities::HasWork(const EntitySystem &system) const
    {
        return std::ranges::any_of(_archetypes, [&system](const auto &archetype) { return Fits(system, *archetype); });
    }

    void Entities::RunSystem(const EntitySystem &system, const float deltaTime, Jobs::WorkerPool &pool)
    {
        struct Piece
        {
            const Archetype *archetype;
            std::size_t chunk;
        };
        std::vector<Piece> pieces;
        for (const auto &archetype : _archetypes)
        {
            if (Fits(system, *archetype))
            {
                for (std::size_t chunk = 0; chunk < archetype->UsedChunks(); ++chunk)
                {
                    pieces.push_back({archetype.get(), chunk});
                }
            }
        }
        if (_commands.size() < pieces.size())
        {
            _commands.resize(pieces.size());
        }

        const auto runPiece = [&](const std::size_t index, const unsigned worker)
        {
            const auto &[archetype, chunk] = pieces[index];
            ChunkView view;
            view._system = system.name;
            view._handles = {archetype->Handles(chunk), archetype->RowsIn(chunk)};
            view._deltaTime = deltaTime;
            view._worker = worker;
            view._index = index;
            view._commands = &_commands[index];
            view._commands->_group = archetype->group;
            view._columns.reserve(system.writes.size() + system.reads.size() + system.optional.size());
            for (const auto &[list, writable] : {std::pair{&system.writes, true}, std::pair{&system.reads, false}})
            {
                for (const ComponentId type : *list)
                {
                    view._columns.push_back({type, archetype->chunks[chunk].get() + archetype->Find(type)->offset, writable});
                }
            }
            for (const ComponentId type : system.optional)
            {
                if (const Archetype::Column *const column = archetype->Find(type))
                {
                    view._columns.push_back({type, archetype->chunks[chunk].get() + column->offset, true});
                }
            }
            system.update(view);
        };

        struct Running
        {
            Entities &store;
            explicit Running(Entities &entities) : store(entities) { store._running = true; }
            ~Running() { store._running = false; }
        };
        try
        {
            const Running running(*this);
            if (system.begin && !pieces.empty())
            {
                system.begin(system.serial ? 1 : pool.WorkerCount() + 1);
            }
            if (system.serial)
            {
                for (std::size_t i = 0; i < pieces.size(); ++i)
                {
                    runPiece(i, 0);
                }
            }
            else
            {
                pool.ParallelFor(pieces.size(), 1, [&](const Jobs::JobRange &range) { runPiece(range.chunk, range.worker); });
            }
        }
        catch (...)
        {
            for (std::size_t i = 0; i < pieces.size(); ++i)
            {
                _commands[i].Clear();
            }
            if (!system.onError)
            {
                throw;
            }
            try
            {
                throw;
            }
            catch (const std::exception &e)
            {
                system.onError(e.what());
            }
            catch (...)
            {
                system.onError("an unknown exception");
            }
            return;
        }
        if (!_open && std::ranges::any_of(std::span(_commands).first(pieces.size()),
                                          [](const EntityCommands &commands) { return !commands._commands.empty(); }))
        {
            if (_refused.insert(system.name).second)
            {
                Logger::Error(std::format("The entity system {} runs between the ticks of a lockstep or rollback session, where "
                                          "entities cannot be created, destroyed or given other components: what it asked for "
                                          "is left out (docs/entities.html#rollback). Said once.", system.name));
            }
            for (std::size_t i = 0; i < pieces.size(); ++i)
            {
                _commands[i].Clear();
            }
            return;
        }
        for (std::size_t i = 0; i < pieces.size(); ++i)
        {
            Apply(_commands[i]);
        }
    }

    void Entities::Apply(EntityCommands &commands)
    {
        for (const EntityCommands::Command &command : commands._commands)
        {
            switch (command.action)
            {
            case EntityCommands::Action::Create:
                Create(commands._templates[command.data], command.count, nullptr, commands._group);
                break;
            case EntityCommands::Action::Destroy:
                Destroy(command.entity);
                break;
            case EntityCommands::Action::Set:
                Set(command.entity, command.type, std::span(commands._bytes).subspan(command.data, command.count));
                break;
            case EntityCommands::Action::Remove:
                Remove(command.entity, command.type);
                break;
            }
        }
        commands.Clear();
    }

    // ===== EntityGroup =====

    EntityGroup::EntityGroup(Entities &store) { MoveTo(store); }

    void EntityGroup::Reset()
    {
        if (!_lifetime.expired())
        {
            // (not when the number is another group's by now, or nobody's: a rollback went back to before this one)
            if (IsCurrent())
            {
                if (_store->_open)
                {
                    _store->DestroyGroup(_group);
                }
                else
                {
                    Logger::Error("Entities were left without their owner: it was destroyed between the ticks of a lockstep or "
                                  "rollback session (docs/entities.html#rollback)");
                }
            }
        }
        _store = nullptr;
        _lifetime.reset();
        _group = Entities::kNoGroup;
        _serial = 0;
    }

    void EntityGroup::MoveTo(Entities &store)
    {
        if (Store() == &store)
        {
            return;
        }
        Reset();
        TakeOver(store, store.NewGroup());
    }

    bool EntityGroup::IsCurrent() const
    {
        return _group < _store->_groups.size() && _serial != 0 && _store->_groups[_group].serial == _serial;
    }

    void EntityGroup::TakeOver(Entities &store, const std::uint32_t group)
    {
        _store = &store;
        _lifetime = store.Lifetime();
        _group = group;
        _serial = store._groups.at(group).serial;
    }

    std::uint64_t &EntityGroup::Counter()
    {
        return _store->_groups[_group].counter;
    }

    // ===== EntitySourceLink =====

    void EntitySourceLink::Add(Entities &store, EntitySource &source)
    {
        if (_store == &store && _source == &source && !_lifetime.expired())
        {
            return;
        }
        Remove();
        _store = &store;
        _source = &source;
        _lifetime = store.Lifetime();
        store._sources.push_back(&source);
    }

    void EntitySourceLink::Remove()
    {
        if (!_lifetime.expired())
        {
            _store->RemoveSource(*_source);
        }
        _store = nullptr;
        _source = nullptr;
        _lifetime.reset();
    }
}

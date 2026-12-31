#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine
{
    class Component;
}

namespace N2Engine::Jobs
{
    class WorkerPool;
}

namespace N2Engine::ECS
{
    /// The components a new entity gets, and their values.
    class EntityTemplate
    {
    public:
        /// Adds a component with its defaults, or replaces the value of one that is there
        EntityTemplate &With(ComponentId type);
        /// value: as many bytes as the type has (std::invalid_argument otherwise)
        EntityTemplate &With(ComponentId type, std::span<const std::byte> value);
        template <ComponentStruct T>
        EntityTemplate &With(const T &value = T{})
        {
            return With(IdOf<T>(), std::as_bytes(std::span<const T, 1>(&value, 1)));
        }

        [[nodiscard]] const std::map<ComponentId, std::vector<std::byte>> &Values() const { return _values; }

    private:
        std::map<ComponentId, std::vector<std::byte>> _values;
    };

    /**
     * Changes a system asks for while it runs: entities made and destroyed, components added, set and removed. They are
     * made when the system has finished with every chunk, chunk by chunk and in the order asked, so they come out the same
     * however many threads ran it. A change to an entity that is gone by then does nothing.
     */
    class EntityCommands
    {
    public:
        void Create(const EntityTemplate &with, std::size_t count = 1);
        void Destroy(Entity entity);
        /// Adds the component, or sets the one there is
        void Set(Entity entity, ComponentId type, std::span<const std::byte> value);
        template <ComponentStruct T>
        void Set(const Entity entity, const T &value)
        {
            Set(entity, IdOf<T>(), std::as_bytes(std::span<const T, 1>(&value, 1)));
        }
        void Remove(Entity entity, ComponentId type);
        template <ComponentStruct T>
        void Remove(const Entity entity)
        {
            Remove(entity, IdOf<T>());
        }

    private:
        friend class Entities;
        enum class Action : std::uint8_t
        {
            Create,
            Destroy,
            Set,
            Remove,
        };
        struct Command
        {
            Action action;
            Entity entity;
            ComponentId type;
            std::size_t data = 0;  // Set: where its value is in _bytes. Create: which of _templates
            std::size_t count = 0; // Set: its size. Create: how many
        };
        std::vector<Command> _commands;
        std::vector<std::byte> _bytes;
        std::vector<EntityTemplate> _templates;
        std::uint32_t _group = 0; // the chunk's: what it creates belongs to the same

        void Clear();
    };

    /// Where in the frame a system runs.
    enum class SystemStage : std::uint8_t
    {
        /// Every fixed tick, after the components' OnFixedUpdate and before the physics step. The place for whatever the
        /// game's outcome depends on.
        Fixed,
        /// Every frame, after the components' OnLateUpdate and before drawing. For what is only seen.
        Frame,
    };

    class Entities;
    class EntityGroup;
    struct EntitiesSnapshot;

    /// A component that makes entities of its own, such as a Crowd: how a network session has it begin at a moment that is the
    /// same on every machine (docs/entities.html#rollback)
    class EntitySource
    {
    public:
        virtual ~EntitySource() = default;
        [[nodiscard]] virtual const Component &SourceComponent() const = 0;
        [[nodiscard]] virtual EntityGroup &SourceGroup() = 0;
        /// Takes a group and makes the entities it begins with
        virtual void StartEntities() = 0;
    };

    /// What a system gets to work on: some of the entities that have what it asked for, their data in arrays.
    class ChunkView
    {
    public:
        [[nodiscard]] std::size_t Count() const { return _handles.size(); }
        [[nodiscard]] std::span<const Entity> Handles() const { return _handles; }
        [[nodiscard]] float DeltaTime() const { return _deltaTime; }
        /// Which thread this is, for scratch memory (Jobs::JobRange::worker)
        [[nodiscard]] unsigned Worker() const { return _worker; }
        /// Which of the system's chunks this is in this run, from 0; the same whatever the threads
        [[nodiscard]] std::size_t Index() const { return _index; }
        [[nodiscard]] EntityCommands &Commands() const { return *_commands; }

        /// The array of a component the system reads or writes. Throws std::logic_error for one it did not name.
        template <ComponentStruct T>
        [[nodiscard]] std::span<const T> Read() const
        {
            return {static_cast<const T *>(Column(IdOf<T>(), false)), Count()};
        }
        /// The array of a component the system writes. Throws std::logic_error for one it did not name as written.
        template <ComponentStruct T>
        [[nodiscard]] std::span<T> Write() const
        {
            return {static_cast<T *>(Column(IdOf<T>(), true)), Count()};
        }
        /// The same without a C++ type: Count() components in a row
        [[nodiscard]] void *Column(ComponentId type, bool write) const;
        /// The array of an optional component (Entities::Chunks), empty when these entities have none
        template <ComponentStruct T>
        [[nodiscard]] std::span<const T> TryRead() const
        {
            const void *column = Find(IdOf<T>());
            return {static_cast<const T *>(column), column != nullptr ? Count() : 0};
        }
        /// The array of a component in EntitySystem::optional, empty when these entities have none
        template <ComponentStruct T>
        [[nodiscard]] std::span<T> TryWrite() const
        {
            const bool has = Find(IdOf<T>()) != nullptr;
            return {has ? static_cast<T *>(Column(IdOf<T>(), true)) : nullptr, has ? Count() : 0};
        }
        /// Null for a component that was not named, or that these entities do not have
        [[nodiscard]] const void *Find(ComponentId type) const;

    private:
        friend class Entities;
        struct ColumnRef
        {
            ComponentId type;
            void *data;
            bool writable;
        };
        std::string_view _system;
        std::span<const Entity> _handles;
        std::vector<ColumnRef> _columns;
        float _deltaTime = 0.0f;
        unsigned _worker = 0;
        std::size_t _index = 0;
        EntityCommands *_commands = nullptr;
    };

    /// Work done on every entity that has certain components.
    struct EntitySystem
    {
        std::string name;
        SystemStage stage = SystemStage::Fixed;
        /// Systems of a stage run by order, lowest first, and those of the same order as they were added. The engine's own
        /// (AddBuiltInSystems) have kEngineOrder: after a game's, unless it says otherwise.
        int order = 0;
        /// An entity takes part when it has all of `writes` and `reads` and none of `without`
        std::vector<ComponentId> writes{};
        std::vector<ComponentId> reads{};
        std::vector<ComponentId> without{};
        /// Written too, on the entities that have them (ChunkView::TryWrite)
        std::vector<ComponentId> optional{};
        /// Called for each chunk, several at once on different threads: it may touch the chunk's arrays, its commands and
        /// data nobody writes, and nothing else. With `serial` it is called on the caller's thread, chunk by chunk.
        std::function<void(const ChunkView &)> update;
        bool serial = false;
        /// When set, called on the caller's thread before the chunks of a run (if there are any), with how many threads
        /// may call `update`: ChunkView::Worker is below that. For memory each needs its own of.
        std::function<void(unsigned)> begin{};
        /// When set, an exception out of `update` ends here (its message, on the caller's thread) and the later systems
        /// still run: for a system that is not the engine's own. The commands of every chunk are dropped either way.
        std::function<void(const std::string &)> onError{};
        /// The file it is in, when that is one of the game's ("res://entity-systems/steer.lua"): for the profiler
        std::string source{};
        /// Its name in profiler captures, set at its first recorded run
        mutable std::uint32_t profilerName = 0;

        static constexpr int kEngineOrder = 1000;
    };

    /**
     * Many simple things beside a scene's GameObjects (issue #563, docs/entities.html): an entity is a handle and a set of
     * plain structs. Entities with the same set lie together, one array per component, in chunks of kChunkBytes, and
     * systems walk those arrays on the job system's threads.
     *
     * An entity is not a GameObject: it has no scripts. It can follow another one (Parent), and a server sends it (Networked). A scene
     * file and a prefab have it as an object with an EntityObject, which becomes an entity when the scene runs.
     *
     * One thread at a time uses it, and nothing may change it while a system runs (std::logic_error): a system uses its
     * chunk and its commands. The order of entities and of everything done to them is a function of the calls alone.
     */
    class Entities
    {
    public:
        static constexpr std::size_t kChunkBytes = 16 * 1024;

        Entities();
        ~Entities();
        Entities(const Entities &) = delete;
        Entities &operator=(const Entities &) = delete;

        Entity Create(const EntityTemplate &with);
        /// The handles go into `created` when it is not null (appended)
        void Create(const EntityTemplate &with, std::size_t count, std::vector<Entity> *created = nullptr,
                    std::uint32_t group = kNoGroup);
        /// False when it is gone already
        bool Destroy(Entity entity);
        /// Destroys every entity. The systems and the groups stay.
        void Clear();

        /**
         * Groups: entities that belong together, such as those of one Crowd. An entity keeps the group it was created in,
         * and one that a system creates gets the group of the chunk it worked on. Entities of two groups never share a
         * chunk, so a group is counted, walked and destroyed without looking at the others. Systems see all of them.
         */
        static constexpr std::uint32_t kNoGroup = 0;
        /// A number no group has. EntityGroup is the safe way to hold one.
        [[nodiscard]] std::uint32_t NewGroup();
        [[nodiscard]] bool HasGroup(const std::uint32_t group) const { return group < _groups.size() && _groups[group].serial != 0; }
        void ClearGroup(std::uint32_t group);
        /// Destroys its entities; the number may be given out again
        void DestroyGroup(std::uint32_t group);
        [[nodiscard]] std::size_t CountIn(std::uint32_t group) const;
        [[nodiscard]] std::uint32_t GroupOf(Entity entity) const; ///< kNoGroup for one that is gone

        /// The chunks of the entities that have all of `reads`, with the arrays of those and of any of `optional` they have
        /// (ChunkView::TryRead). Read only, in the store's order, and valid until the next change to the store.
        [[nodiscard]] std::vector<ChunkView> Chunks(std::span<const ComponentId> reads,
                                                    std::span<const ComponentId> optional = {},
                                                    std::optional<std::uint32_t> group = {}) const;
        /// How many entities have all of `types`
        [[nodiscard]] std::size_t CountWith(std::span<const ComponentId> types) const;

        struct ComponentSet
        {
            std::vector<ComponentId> types; ///< sorted
            std::size_t count = 0;
        };
        /// Which components the entities have together, and how many have exactly those, the most first
        [[nodiscard]] std::vector<ComponentSet> Sets() const;

        /// Those that have all of `types`, at most `most`, in the store's order. That changes as entities come and go, and is
        /// the same on machines whose entities are the same.
        [[nodiscard]] std::vector<Entity> With(std::span<const ComponentId> types,
                                               std::size_t most = static_cast<std::size_t>(-1)) const;

        /// Expires with the store
        [[nodiscard]] std::weak_ptr<const void> Lifetime() const { return _lifetime; }

        [[nodiscard]] bool IsAlive(Entity entity) const;
        [[nodiscard]] std::size_t Count() const { return _count; }
        /// Bytes held for entities, used or not
        [[nodiscard]] std::size_t MemoryBytes() const;

        [[nodiscard]] bool Has(Entity entity, ComponentId type) const;
        /// Its components, sorted; none when it is gone
        [[nodiscard]] std::vector<ComponentId> TypesOf(Entity entity) const;
        /// Adds the component or sets the one there is. False when the entity is gone.
        bool Set(Entity entity, ComponentId type, std::span<const std::byte> value);
        /// False when the entity is gone or has none
        bool Remove(Entity entity, ComponentId type);
        /// Null when the entity is gone or has none. Valid until the next change to this store.
        [[nodiscard]] void *Get(Entity entity, ComponentId type);
        [[nodiscard]] const void *Get(Entity entity, ComponentId type) const;

        template <ComponentStruct T>
        [[nodiscard]] bool Has(const Entity entity) const { return Has(entity, IdOf<T>()); }
        template <ComponentStruct T>
        bool Set(const Entity entity, const T &value)
        {
            return Set(entity, IdOf<T>(), std::as_bytes(std::span<const T, 1>(&value, 1)));
        }
        template <ComponentStruct T>
        bool Remove(const Entity entity) { return Remove(entity, IdOf<T>()); }
        template <ComponentStruct T>
        [[nodiscard]] T *Get(const Entity entity) { return static_cast<T *>(Get(entity, IdOf<T>())); }
        template <ComponentStruct T>
        [[nodiscard]] const T *Get(const Entity entity) const { return static_cast<const T *>(Get(entity, IdOf<T>())); }

        /// Throws std::invalid_argument for a system with no name, no function, no component, a name that is taken, or a
        /// component it names twice
        void AddSystem(EntitySystem system);
        /// False when there is none of that name
        bool RemoveSystem(std::string_view name);
        /// The names, in the order they run
        [[nodiscard]] std::vector<std::string> SystemNames(SystemStage stage) const;

        /**
         * Lockstep and rollback (docs/entities.html#rollback). Save and Restore copy everything but the systems and the
         * sources. Restore makes the store what it was: the same handles, order and groups, so what happens next happens
         * again.
         */
        void Save(EntitiesSnapshot &out, Jobs::WorkerPool &pool) const;
        /// `foreign`: made by another store, maybe of another process. All of it is checked before anything changes, and the
        /// error says what is wrong. No EntityGroup here has one of its groups until EntityGroup::TakeOver.
        [[nodiscard]] std::expected<void, std::string> Restore(const EntitiesSnapshot &from, bool foreign, Jobs::WorkerPool &pool);
        /// Of what decides the future: equal on machines whose entities are the same. Left out: components that a system of
        /// the frame writes and no fixed system names, and bytes that no field describes. Nullopt for a store that has never
        /// had an entity or a group.
        [[nodiscard]] std::optional<std::uint64_t> HashSimulatedState(Jobs::WorkerPool &pool) const;
        /// For each component that a system of the frame writes and a fixed one uses, a sentence naming the three. Such a
        /// value depends on the frame rate.
        [[nodiscard]] std::vector<std::string> FrameWritesOfTickState() const;
        /// Empty, as if new, with the systems and the sources kept. Every EntityGroup is without its group then.
        void StartOver();

        /// Whether it may be changed now. A session closes it between ticks: Create, Destroy, Set, Remove and the groups
        /// then throw std::logic_error, and what a frame system asks for is dropped with an error.
        void SetOpen(const bool open) { _open = open; }
        [[nodiscard]] bool IsOpen() const { return _open; }
        /// Whether a session starts the sources (StartEntities), rather than they themselves
        void SetStartsSources(const bool starts) { _startsSources = starts; }
        [[nodiscard]] bool StartsSources() const { return _startsSources; }
        /// Those that registered (EntitySourceLink), in no meaningful order
        [[nodiscard]] const std::vector<EntitySource *> &Sources() const { return _sources; }
        /// It is in Sources() no longer
        void RemoveSource(const EntitySource &source) { std::erase(_sources, &source); }

        /// Runs the systems of a stage, each on all its chunks before the next begins. An exception from a system (the
        /// first chunk's that threw) is thrown here, with that system's commands dropped and the later systems not run.
        void Run(SystemStage stage, float deltaTime, Jobs::WorkerPool &pool);

    private:
        struct Archetype;
        struct Slot
        {
            std::uint32_t generation = 1;
            std::uint32_t archetype = kNone;
            std::size_t row = 0;
        };
        static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

        std::vector<std::unique_ptr<Archetype>> _archetypes;
        std::map<std::pair<std::uint32_t, std::vector<ComponentId>>, std::uint32_t> _byTypes; // with the group
        struct Group
        {
            std::uint64_t serial = 0; // of this process; 0: the number is free
            std::uint64_t counter = 0; // its owner's (EntityGroup::Counter)
        };
        std::vector<Group> _groups{Group{.serial = 1}}; // kNoGroup is always there
        std::uint64_t _nextSerial = 2;                  // never goes back, so a group that was undone is never mistaken
        std::vector<EntitySource *> _sources;
        std::set<std::string> _refused; // the frame systems whose commands were dropped, said once each
        bool _open = true;
        bool _startsSources = false;
        std::shared_ptr<const int> _lifetime = std::make_shared<const int>(0);
        std::vector<Slot> _slots;
        std::vector<std::uint32_t> _freeSlots; // the last one freed is used first
        std::size_t _count = 0;
        std::vector<EntitySystem> _systems; // in the order they run
        std::vector<EntityCommands> _commands; // one per chunk of the system running; kept for their memory
        bool _running = false;

        friend class EntityGroup;
        friend class EntitySourceLink;
        void CheckNotRunning() const;
        void CheckMayChange() const;
        std::uint32_t ArchetypeOf(std::uint32_t group, const std::vector<ComponentId> &types);
        void EmptyArchetype(Archetype &archetype);
        const Slot *Find(Entity entity) const;
        Entity TakeSlot();
        void RemoveRow(std::uint32_t archetype, std::size_t row);
        void MoveTo(Entity entity, std::uint32_t archetype);
        void Apply(EntityCommands &commands);
        static bool Fits(const EntitySystem &system, const Archetype &archetype);
        /// Whether there is an entity it works on
        bool HasWork(const EntitySystem &system) const;
        void RunSystem(const EntitySystem &system, float deltaTime, Jobs::WorkerPool &pool);
    };

    /// A group of a store and its entities, which end with it. Safe to keep past the store's end.
    class EntityGroup
    {
    public:
        EntityGroup() = default;
        explicit EntityGroup(Entities &store);
        ~EntityGroup() { Reset(); }
        EntityGroup(const EntityGroup &) = delete;
        EntityGroup &operator=(const EntityGroup &) = delete;

        /// Destroys the entities. Not from inside a system.
        void Reset();
        /// Gives this group up and takes a new one of `store`, unless it is one of that store already
        void MoveTo(Entities &store);
        /// The store, or null without one, once it is gone, or while a rollback is before the group was made
        [[nodiscard]] Entities *Store() const { return _lifetime.expired() || !IsCurrent() ? nullptr : _store; }
        [[nodiscard]] std::uint32_t Number() const { return _group; }
        [[nodiscard]] std::size_t Count() const { return Store() != nullptr ? _store->CountIn(_group) : 0; }
        /// A number for the owner's own use that is saved and restored with the group, 0 at first. Only while Store() is
        /// not null.
        [[nodiscard]] std::uint64_t &Counter();
        /// Makes the group of that number, which is there, this one, and leaves the one before as it is
        void TakeOver(Entities &store, std::uint32_t group);

    private:
        [[nodiscard]] bool IsCurrent() const;

        Entities *_store = nullptr;
        std::weak_ptr<const void> _lifetime;
        std::uint32_t _group = Entities::kNoGroup;
        std::uint64_t _serial = 0;
    };

    /// Has a source in its store's Sources() for as long as this lives. Safe to keep past the store's end.
    class EntitySourceLink
    {
    public:
        EntitySourceLink() = default;
        ~EntitySourceLink() { Remove(); }
        EntitySourceLink(const EntitySourceLink &) = delete;
        EntitySourceLink &operator=(const EntitySourceLink &) = delete;

        void Add(Entities &store, EntitySource &source);
        void Remove();

    private:
        Entities *_store = nullptr;
        EntitySource *_source = nullptr;
        std::weak_ptr<const void> _lifetime;
    };
}

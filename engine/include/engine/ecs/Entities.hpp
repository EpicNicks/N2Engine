#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/ecs/EntityTypes.hpp"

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

    /// What a system gets to work on: some of the entities that have what it asked for, their data in arrays.
    class ChunkView
    {
    public:
        [[nodiscard]] std::size_t Count() const { return _handles.size(); }
        [[nodiscard]] std::span<const Entity> Handles() const { return _handles; }
        [[nodiscard]] float DeltaTime() const { return _deltaTime; }
        /// Which thread this is, for scratch memory (Jobs::JobRange::worker)
        [[nodiscard]] unsigned Worker() const { return _worker; }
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
        EntityCommands *_commands = nullptr;
    };

    /// Work done on every entity that has certain components.
    struct EntitySystem
    {
        std::string name;
        SystemStage stage = SystemStage::Fixed;
        /// Systems of a stage run by order, lowest first, and those of the same order as they were added. The engine's own
        /// (MoveSystem, LifetimeSystem) have kEngineOrder: after a game's, unless it says otherwise.
        int order = 0;
        /// An entity takes part when it has all of `writes` and `reads` and none of `without`
        std::vector<ComponentId> writes{};
        std::vector<ComponentId> reads{};
        std::vector<ComponentId> without{};
        /// Called for each chunk, several at once on different threads: it may touch the chunk's arrays, its commands and
        /// data nobody writes, and nothing else. With `serial` it is called on the caller's thread, chunk by chunk.
        std::function<void(const ChunkView &)> update;
        bool serial = false;

        static constexpr int kEngineOrder = 1000;
    };

    /**
     * Many simple things beside a scene's GameObjects (issue #563, docs/entities.html): an entity is a handle and a set of
     * plain structs. Entities with the same set lie together, one array per component, in chunks of kChunkBytes, and
     * systems walk those arrays on the job system's threads.
     *
     * An entity is not a GameObject: it is in no hierarchy, no scene file, no prefab and no replication.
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
        void Create(const EntityTemplate &with, std::size_t count, std::vector<Entity> *created = nullptr);
        /// False when it is gone already
        bool Destroy(Entity entity);
        /// Destroys every entity. The systems stay.
        void Clear();

        [[nodiscard]] bool IsAlive(Entity entity) const;
        [[nodiscard]] std::size_t Count() const { return _count; }
        /// Bytes held for entities, used or not
        [[nodiscard]] std::size_t MemoryBytes() const;

        [[nodiscard]] bool Has(Entity entity, ComponentId type) const;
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
        std::map<std::vector<ComponentId>, std::uint32_t> _byTypes;
        std::vector<Slot> _slots;
        std::vector<std::uint32_t> _freeSlots; // the last one freed is used first
        std::size_t _count = 0;
        std::vector<EntitySystem> _systems; // in the order they run
        std::vector<EntityCommands> _commands; // one per chunk of the system running; kept for their memory
        bool _running = false;

        void CheckNotRunning() const;
        std::uint32_t ArchetypeOf(const std::vector<ComponentId> &types);
        const Slot *Find(Entity entity) const;
        Entity TakeSlot();
        void RemoveRow(std::uint32_t archetype, std::size_t row);
        void MoveTo(Entity entity, std::uint32_t archetype);
        void Apply(EntityCommands &commands);
        void RunSystem(const EntitySystem &system, float deltaTime, Jobs::WorkerPool &pool);
    };
}

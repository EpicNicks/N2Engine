#include "engine/plugins/PluginEntities.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <format>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityQueries.hpp"
#include "engine/ecs/Steering.hpp"
#include "engine/plugins/PluginRegistry.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using ECS::ComponentId;
        using ECS::Entity;

        // The plugin's structs are the engine's
        static_assert(sizeof(n2_entity) == sizeof(Entity) && offsetof(n2_entity, slot) == offsetof(Entity, slot) &&
                      offsetof(n2_entity, generation) == offsetof(Entity, generation) && alignof(n2_entity) == alignof(Entity));
        static_assert(sizeof(n2_position) == sizeof(ECS::Position) && sizeof(n2_rotation) == sizeof(ECS::Rotation) &&
                      sizeof(n2_scale) == sizeof(ECS::Scale) && sizeof(n2_velocity) == sizeof(ECS::Velocity) &&
                      sizeof(n2_lifetime) == sizeof(ECS::Lifetime) && sizeof(n2_tint) == sizeof(ECS::Tint) &&
                      sizeof(n2_parent) == sizeof(ECS::Parent) &&
                      offsetof(n2_parent, position) == offsetof(ECS::Parent, position) &&
                      offsetof(n2_parent, rotation) == offsetof(ECS::Parent, rotation) &&
                      offsetof(n2_parent, scale) == offsetof(ECS::Parent, scale));
        static_assert(sizeof(n2_asset_id) == sizeof(Math::UUID) && sizeof(n2_look) == sizeof(ECS::Look) &&
                      offsetof(n2_look, materials) == offsetof(ECS::Look, material));
        static_assert(sizeof(n2_networked) == sizeof(ECS::Networked) &&
                      offsetof(n2_networked, radius) == offsetof(ECS::Networked, radius) &&
                      offsetof(n2_networked, jump) == offsetof(ECS::Networked, jump));
        static_assert(sizeof(n2_sprite) == sizeof(ECS::Sprite) && offsetof(n2_sprite, size) == offsetof(ECS::Sprite, size) &&
                      offsetof(n2_sprite, region_size) == offsetof(ECS::Sprite, regionSize) &&
                      offsetof(n2_sprite, sorting_order) == offsetof(ECS::Sprite, sortingOrder) &&
                      offsetof(n2_sprite, circle) == offsetof(ECS::Sprite, circle) && sizeof(bool) == 1);
        static_assert(sizeof(n2_body_shape) == sizeof(ECS::BodyShape) &&
                      offsetof(n2_body_shape, half_extents) == offsetof(ECS::BodyShape, halfExtents) &&
                      offsetof(n2_body_shape, radius) == offsetof(ECS::BodyShape, radius) &&
                      offsetof(n2_body_shape, height) == offsetof(ECS::BodyShape, height) &&
                      offsetof(n2_body_shape, offset) == offsetof(ECS::BodyShape, offset) &&
                      N2_BODY_CAPSULE == static_cast<int>(ECS::BodyShapeKind::Capsule));
        static_assert(sizeof(n2_body) == sizeof(ECS::Body) && sizeof(n2_steering) == sizeof(ECS::Steering) &&
                      offsetof(n2_steering, look_ahead) == offsetof(ECS::Steering, lookAhead) &&
                      offsetof(n2_steering, plane) == offsetof(ECS::Steering, plane) && sizeof(n2_seek) == sizeof(ECS::Seek) &&
                      offsetof(n2_seek, entity) == offsetof(ECS::Seek, entity) &&
                      offsetof(n2_seek, stopping_distance) == offsetof(ECS::Seek, stoppingDistance) &&
                      sizeof(n2_flee) == sizeof(ECS::Flee) && offsetof(n2_flee, distance) == offsetof(ECS::Flee, distance) &&
                      N2_STEER_PICTURE == static_cast<int>(ECS::SteerPlane::Picture) &&
                      N2_STEER_SPACE == static_cast<int>(ECS::SteerPlane::Space));
        static_assert(N2_NO_ENTITY_TYPE == ComponentId{}.index);
        static_assert(N2_PLUGIN_MAX_ENTITY_TYPES > 0 && N2_PLUGIN_MAX_SYSTEMS > 0);

        /// A plugin's own name for something: letters, digits and '_', not empty, at most 64
        bool ReadOwnName(const char *text, std::string &out)
        {
            if (text == nullptr)
            {
                return false;
            }
            const std::size_t length = ::strnlen(text, PluginRegistry::MaxNameLength + 1);
            out.assign(text, length);
            return length > 0 && length <= PluginRegistry::MaxNameLength && std::ranges::all_of(out, [](const char c)
            {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            });
        }

        std::optional<ECS::FieldKind> KindOf(const std::uint32_t kind)
        {
            switch (kind)
            {
            case N2_FIELD_BOOL:
                return ECS::FieldKind::Bool;
            case N2_FIELD_INT:
                return ECS::FieldKind::Int;
            case N2_FIELD_FLOAT:
                return ECS::FieldKind::Float;
            case N2_FIELD_VECTOR2:
                return ECS::FieldKind::Vector2;
            case N2_FIELD_VECTOR3:
                return ECS::FieldKind::Vector3;
            case N2_FIELD_VECTOR4:
                return ECS::FieldKind::Vector4;
            case N2_FIELD_QUATERNION:
                return ECS::FieldKind::Quaternion;
            case N2_FIELD_COLOR:
                return ECS::FieldKind::Color;
            case N2_FIELD_ENTITY:
                return ECS::FieldKind::Entity;
            case N2_FIELD_ASSET_ID:
                return ECS::FieldKind::Asset;
            default:
                return std::nullopt;
            }
        }

        // ----- the commands of a chunk, for a plugin's system; on any thread, so nothing here logs -----

        /// Runs `work`; nothing may be thrown into a plugin
        template <typename Work>
        int Ask(const Work &work)
        {
            try
            {
                return work();
            }
            catch (...)
            {
                return N2_BAD_VALUE;
            }
        }

        const ECS::ComponentDesc *DescOf(const n2_entity_type type)
        {
            // Throws std::out_of_range for a type nobody has, which Ask turns into N2_BAD_VALUE
            return &ECS::ComponentTypes::Get(ComponentId{type});
        }

        int CommandCreate(void *context, const n2_entity_value *values, const std::uint32_t valueCount,
                          const std::uint32_t count)
        {
            return Ask([&]
            {
                if (valueCount > 0 && values == nullptr)
                {
                    return N2_BAD_VALUE;
                }
                ECS::EntityTemplate with;
                for (const n2_entity_value &value : std::span(values, valueCount))
                {
                    const ECS::ComponentDesc *desc = DescOf(value.type);
                    value.value == nullptr
                        ? with.With(ComponentId{value.type})
                        : with.With(ComponentId{value.type}, {static_cast<const std::byte *>(value.value), desc->size});
                }
                static_cast<ECS::EntityCommands *>(context)->Create(with, count);
                return N2_OK;
            });
        }

        int CommandDestroy(void *context, const n2_entity entity)
        {
            return Ask([&]
            {
                static_cast<ECS::EntityCommands *>(context)->Destroy({entity.slot, entity.generation});
                return N2_OK;
            });
        }

        int CommandSet(void *context, const n2_entity entity, const n2_entity_type type, const void *value)
        {
            return Ask([&]
            {
                const ECS::ComponentDesc *desc = DescOf(type);
                const std::span<const std::byte> bytes =
                    value == nullptr ? std::span<const std::byte>(desc->defaults)
                                     : std::span(static_cast<const std::byte *>(value), desc->size);
                static_cast<ECS::EntityCommands *>(context)->Set({entity.slot, entity.generation}, ComponentId{type}, bytes);
                return N2_OK;
            });
        }

        int CommandRemove(void *context, const n2_entity entity, const n2_entity_type type)
        {
            return Ask([&]
            {
                static_cast<void>(DescOf(type));
                static_cast<ECS::EntityCommands *>(context)->Remove({entity.slot, entity.generation}, ComponentId{type});
                return N2_OK;
            });
        }

        constexpr n2_entity_commands kCommands{
            .struct_size = static_cast<std::uint32_t>(sizeof(n2_entity_commands)),
            .reserved = 0,
            .create = &CommandCreate,
            .destroy = &CommandDestroy,
            .set = &CommandSet,
            .remove = &CommandRemove,
        };

        /// One chunk of a plugin's system. Throws std::runtime_error with the plugin's message when it fails.
        void CallSystem(const PluginSystem &system, const std::vector<ComponentId> &writes,
                        const std::vector<ComponentId> &reads, const ECS::ChunkView &chunk)
        {
            std::array<void *, 2 * N2_SYSTEM_MAX_COMPONENTS> columns{};
            std::size_t column = 0;
            for (const ComponentId type : writes)
            {
                columns[column++] = chunk.Column(type, true);
            }
            for (const ComponentId type : reads)
            {
                columns[column++] = chunk.Column(type, false);
            }
            n2_chunk view{};
            view.struct_size = static_cast<std::uint32_t>(sizeof(n2_chunk));
            view.count = static_cast<std::uint32_t>(chunk.Count());
            view.entities = reinterpret_cast<const n2_entity *>(chunk.Handles().data());
            view.columns = columns.data();
            view.delta_time = chunk.DeltaTime();
            view.worker = chunk.Worker();
            view.commands = &kCommands;
            view.commands_context = &chunk.Commands();
            std::array<char, N2_PLUGIN_ERROR_CAPACITY> message{};
            if (system.update(system.user, &view, message.data(), static_cast<std::uint32_t>(message.size())) != 0)
            {
                message.back() = '\0';
                throw std::runtime_error(message.front() != '\0' ? message.data() : "no reason given");
            }
        }
    }

    std::expected<PluginEntityType, std::string> ReadPluginEntityType(const n2_entity_component *component)
    {
        // Nothing past struct_size is read
        if (component == nullptr || component->struct_size < offsetof(n2_entity_component, type) + sizeof(component->type))
        {
            return std::unexpected(std::string("an entity component is null or its struct_size is too small"));
        }
        PluginEntityType type;
        if (!ReadOwnName(component->name, type.desc.name))
        {
            return std::unexpected(
                std::string("an entity component's name is not letters, digits and '_', at most 64 characters"));
        }
        const auto refuse = [&type](const std::string &why)
        {
            return std::unexpected(std::format("the entity component '{}': {}", type.desc.name, why));
        };
        type.desc.size = component->size;
        type.desc.alignment = component->alignment;
        // Checked here for what is copied below; ECS::ComponentTypes::Register checks the rest
        if (component->size == 0 || component->size > ECS::ComponentTypes::kMaxSize)
        {
            return refuse(std::format("its size is {} bytes, not 1 to {}", component->size, ECS::ComponentTypes::kMaxSize));
        }
        if (component->field_count > component->size)
        {
            return refuse("it has more fields than bytes");
        }
        if (component->field_count > 0 &&
            (component->fields == nullptr || component->field_size < sizeof(n2_entity_field) ||
             component->field_size % alignof(n2_entity_field) != 0))
        {
            return refuse("its fields are null or their field_size is wrong");
        }
        for (std::uint32_t i = 0; i < component->field_count; ++i)
        {
            // A later header's fields may be longer
            n2_entity_field field{};
            std::memcpy(&field, reinterpret_cast<const unsigned char *>(component->fields) +
                                    static_cast<std::size_t>(i) * component->field_size, sizeof(field));
            ECS::FieldDesc desc;
            if (!ReadOwnName(field.name, desc.name))
            {
                return refuse("a field's name is not letters, digits and '_', at most 64 characters");
            }
            const auto kind = KindOf(field.kind);
            if (!kind)
            {
                return refuse(std::format("the field '{}' is of kind {}, which an entity component cannot have", desc.name,
                                          field.kind));
            }
            desc.kind = *kind;
            desc.offset = field.offset;
            type.desc.fields.push_back(std::move(desc));
        }
        type.desc.defaults.assign(component->size, std::byte{0});
        if (component->defaults != nullptr)
        {
            // The fields only: what lies between them may be anything, and peers compare the defaults
            const auto *bytes = static_cast<const std::byte *>(component->defaults);
            for (const ECS::FieldDesc &field : type.desc.fields)
            {
                const std::size_t size = ECS::FieldSize(field.kind);
                if (field.offset <= component->size && size <= component->size - field.offset)
                {
                    std::copy_n(bytes + field.offset, size, type.desc.defaults.begin() +
                                                                static_cast<std::ptrdiff_t>(field.offset));
                }
            }
        }
        type.out = component->type;
        return type;
    }

    std::expected<PluginSystem, std::string> ReadPluginSystem(const n2_system *system)
    {
        if (system == nullptr || system->struct_size < offsetof(n2_system, user) + sizeof(system->user))
        {
            return std::unexpected(std::string("a system is null or its struct_size is too small"));
        }
        PluginSystem result;
        if (!ReadOwnName(system->name, result.name))
        {
            return std::unexpected(std::string("a system's name is not letters, digits and '_', at most 64 characters"));
        }
        const auto refuse = [&result](const std::string &why)
        {
            return std::unexpected(std::format("the system '{}': {}", result.name, why));
        };
        if (system->update == nullptr)
        {
            return refuse("its function is null");
        }
        if (system->stage != N2_STAGE_FIXED && system->stage != N2_STAGE_FRAME)
        {
            return refuse(std::format("there is no stage {}", system->stage));
        }
        if ((system->flags & ~N2_SYSTEM_SERIAL) != 0)
        {
            return refuse("it has a flag this engine does not know");
        }
        if (system->write_count == 0 && system->read_count == 0)
        {
            return refuse("it names no component");
        }
        std::set<std::string> names;
        const auto read = [&](const char *const *from, const std::uint32_t count, std::vector<std::string> &to)
            -> std::optional<std::string>
        {
            if (count > N2_SYSTEM_MAX_COMPONENTS)
            {
                return std::format("it names more than {} components", N2_SYSTEM_MAX_COMPONENTS);
            }
            if (count > 0 && from == nullptr)
            {
                return "a list of components is null";
            }
            for (const char *const name : std::span(from, count))
            {
                // "<plugin>.<name>"
                if (name == nullptr || ::strnlen(name, 2 * PluginRegistry::MaxNameLength + 2) > 2 * PluginRegistry::MaxNameLength + 1)
                {
                    return "a component's name is null or too long";
                }
                if (!names.emplace(name).second)
                {
                    return std::format("it names '{}' twice", name);
                }
                to.emplace_back(name);
            }
            return std::nullopt;
        };
        for (const auto &problem : {read(system->writes, system->write_count, result.writes),
                                    read(system->reads, system->read_count, result.reads),
                                    read(system->without, system->without_count, result.without)})
        {
            if (problem)
            {
                return refuse(*problem);
            }
        }
        result.stage = system->stage;
        result.order = system->order;
        result.serial = (system->flags & N2_SYSTEM_SERIAL) != 0;
        result.update = system->update;
        result.user = system->user;
        return result;
    }

    std::optional<std::string> RegisterPluginEntityTypes(Plugin &plugin)
    {
        std::vector<ComponentId> ids;
        for (PluginEntityType &type : plugin.entityTypes)
        {
            type.desc.name = plugin.name + '.' + type.desc.name;
            try
            {
                ids.push_back(ECS::ComponentTypes::Register(type.desc));
            }
            catch (const std::exception &e)
            {
                return e.what();
            }
        }
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            if (plugin.entityTypes[i].out != nullptr)
            {
                *plugin.entityTypes[i].out = ids[i].index;
            }
        }
        return std::nullopt;
    }

    ECS::ComponentId FindEntityType(const std::string_view plugin, const std::string_view name)
    {
        ECS::RegisterBuiltInTypes();
        if (name.find('.') == std::string_view::npos)
        {
            if (const ComponentId own = ECS::ComponentTypes::Find(std::format("{}.{}", plugin, name)); own.IsValid())
            {
                return own;
            }
        }
        return ECS::ComponentTypes::Find(name);
    }

    void AddPluginSystems(ECS::Entities &entities)
    {
        for (const Plugin *plugin : PluginRegistry::Instance().Loaded())
        {
            for (const PluginSystem &system : plugin->systems)
            {
                const std::string name = plugin->name + '.' + system.name;
                std::string missing;
                const auto find = [&](const std::vector<std::string> &names)
                {
                    std::vector<ComponentId> types;
                    for (const std::string &wanted : names)
                    {
                        const ComponentId type = FindEntityType(plugin->name, wanted);
                        if (type.IsValid())
                        {
                            types.push_back(type);
                        }
                        else if (missing.empty())
                        {
                            missing = wanted;
                        }
                    }
                    return types;
                };
                ECS::EntitySystem added;
                added.name = name;
                added.stage = system.stage == N2_STAGE_FRAME ? ECS::SystemStage::Frame : ECS::SystemStage::Fixed;
                added.order = system.order;
                added.writes = find(system.writes);
                added.reads = find(system.reads);
                added.without = find(system.without);
                if (!missing.empty())
                {
                    Logger::Error(std::format("The entity system {} is left out: there is no entity component '{}'", name,
                                              missing));
                    continue;
                }
                added.serial = system.serial;
                added.update = [&system, writes = added.writes, reads = added.reads](const ECS::ChunkView &chunk)
                {
                    CallSystem(system, writes, reads, chunk);
                };
                added.onError = [name, said = std::set<std::string>()](const std::string &why) mutable
                {
                    if (said.size() < 100 && said.insert(why).second)
                    {
                        Logger::Error(std::format("The entity system {} failed: {} (said once)", name, why));
                    }
                };
                try
                {
                    entities.AddSystem(std::move(added));
                }
                catch (const std::exception &e)
                {
                    Logger::Error(std::format("The entity system {} is left out: {}", name, e.what()));
                }
            }
        }
    }
}

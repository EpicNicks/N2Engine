#include "engine/ecs/EntityInspection.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <format>
#include <map>
#include <span>
#include <system_error>
#include <utility>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/EntityJson.hpp"
#include "engine/ecs/EntityTypes.hpp"
#include "engine/serialization/FieldInfo.hpp"

#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaSystems.hpp"
#endif

namespace N2Engine::ECS
{
    namespace
    {
        using Json = nlohmann::json;

        N2Engine::FieldKind ShownAs(const FieldKind kind)
        {
            using Shown = N2Engine::FieldKind;
            switch (kind)
            {
            case FieldKind::Bool:
                return Shown::Bool;
            case FieldKind::Int:
                return Shown::Int;
            case FieldKind::Float:
                return Shown::Float;
            case FieldKind::Vector2:
                return Shown::Vector2;
            case FieldKind::Vector3:
                return Shown::Vector3;
            case FieldKind::Vector4:
                return Shown::Vector4;
            case FieldKind::Quaternion:
                return Shown::Quaternion;
            case FieldKind::Color:
                return Shown::Color;
            case FieldKind::Asset:
                return Shown::AssetRef;
            case FieldKind::Entity:
                break;
            }
            return Shown::Json;
        }

        Json NamesOf(const std::vector<ComponentId> &types)
        {
            std::vector<std::string> names;
            for (const ComponentId type : types)
            {
                names.push_back(ComponentTypes::Get(type).name);
            }
            std::ranges::sort(names);
            return names;
        }
    }

    std::string EntityToText(const Entity entity)
    {
        return std::format("{}:{}", entity.slot, entity.generation);
    }

    std::optional<Entity> EntityFromText(const std::string_view text)
    {
        Entity entity;
        const char *const end = text.data() + text.size();
        const auto [colon, slotError] = std::from_chars(text.data(), end, entity.slot);
        if (slotError != std::errc{} || colon == end || *colon != ':')
        {
            return std::nullopt;
        }
        const auto [last, error] = std::from_chars(colon + 1, end, entity.generation);
        return error == std::errc{} && last == end && entity ? std::optional(entity) : std::nullopt;
    }

    Json DescribeType(const ComponentDesc &desc)
    {
        Json fields = Json::array();
        for (const FieldDesc &field : desc.fields)
        {
            FieldInfo info;
            info.name = field.name;
            info.displayName = DefaultDisplayName(field.name);
            info.kind = ShownAs(field.kind);
            info.typeName = FieldKindName(field.kind);
            info.readOnly = field.kind == FieldKind::Entity; // a handle is given by a system, not typed in
            if (field.kind == FieldKind::Asset && desc.name == "Look")
            {
                info.assetType = field.name == "mesh" ? "Mesh" : "Material";
            }
            if (field.kind == FieldKind::Asset && desc.name == "Sprite")
            {
                info.assetType = "Texture";
            }
            fields.push_back(info.ToJson());
        }
        return {{"typeName", desc.name},
                {"whole", WholeField(desc) != nullptr},
                {"fields", std::move(fields)},
                {"defaults", ToJson(desc, desc.defaults)}};
    }

    Json DescribeTypes()
    {
        RegisterBuiltInTypes();
        std::map<std::string, Json> types;
        for (const ComponentId type : ComponentTypes::All())
        {
            const ComponentDesc &desc = ComponentTypes::Get(type);
            types.emplace(desc.name, DescribeType(desc));
        }
        std::vector<std::string> problems;
#ifdef N2ENGINE_SCRIPTING_ENABLED
        for (const ComponentDesc &desc : Scripting::LuaSystems::DescribedComponents(problems))
        {
            types.try_emplace(desc.name, DescribeType(desc));
        }
#endif
        Json list = Json::array();
        for (auto &[name, type] : types)
        {
            list.push_back(std::move(type));
        }
        return {{"types", std::move(list)}, {"problems", problems}};
    }

    std::expected<Json, std::string> ListEntities(const Entities *const store, const std::vector<std::string> &names,
                                                  const std::size_t most)
    {
        if (store == nullptr)
        {
            return Json{{"total", 0},           {"matching", 0},           {"memoryBytes", 0},         {"open", true},
                        {"sets", Json::array()}, {"entities", Json::array()}, {"systems", Json::array()}};
        }
        std::vector<ComponentId> types;
        for (const std::string &name : names)
        {
            const ComponentId type = ComponentTypes::Find(name);
            if (!type.IsValid())
            {
                return std::unexpected(std::format("There is no entity component '{}'", name));
            }
            types.push_back(type);
        }
        Json sets = Json::array();
        std::size_t matching = 0;
        for (const Entities::ComponentSet &set : store->Sets())
        {
            if (std::ranges::all_of(types, [&](const ComponentId type) { return std::ranges::binary_search(set.types, type); }))
            {
                matching += set.count;
                sets.push_back({{"components", NamesOf(set.types)}, {"count", set.count}});
            }
        }
        Json entities = Json::array();
        for (const Entity entity : store->With(types, most))
        {
            entities.push_back(EntityToText(entity));
        }
        Json systems = Json::array();
        for (const auto &[stage, called] : {std::pair(SystemStage::Fixed, "fixed"), std::pair(SystemStage::Frame, "frame")})
        {
            for (const std::string &name : store->SystemNames(stage))
            {
                systems.push_back({{"name", name}, {"stage", called}});
            }
        }
        return Json{{"total", store->Count()},   {"matching", matching},           {"memoryBytes", store->MemoryBytes()},
                    {"open", store->IsOpen()},   {"sets", std::move(sets)},        {"entities", std::move(entities)},
                    {"systems", std::move(systems)}};
    }

    Json DescribeEntity(const Entities &store, const Entity entity)
    {
        Json components = Json::object();
        for (const ComponentId type : store.TypesOf(entity))
        {
            const ComponentDesc &desc = ComponentTypes::Get(type);
            const std::span bytes(static_cast<const std::byte *>(store.Get(entity, type)), desc.size);
            Json value = ToJson(desc, bytes);
            for (const FieldDesc &field : desc.fields)
            {
                if (field.kind == FieldKind::Entity)
                {
                    Entity other;
                    std::memcpy(&other, bytes.data() + field.offset, sizeof(other));
                    value[field.name] = other ? EntityToText(other) : "";
                }
            }
            components[desc.name] = std::move(value);
        }
        return {{"entity", EntityToText(entity)}, {"components", std::move(components)}};
    }

    std::expected<void, std::string> SetEntityValue(Entities &store, const Entity entity, const std::string &component,
                                                    const Json &value)
    {
        if (!store.IsOpen())
        {
            return std::unexpected("A network session runs the entities: changing one here would part this machine from the others");
        }
        if (!store.IsAlive(entity))
        {
            return std::unexpected(std::format("There is no entity {}", EntityToText(entity)));
        }
        const ComponentId type = ComponentTypes::Find(component);
        if (!type.IsValid())
        {
            return std::unexpected(std::format("There is no entity component '{}'", component));
        }
        const ComponentDesc &desc = ComponentTypes::Get(type);
        std::vector<std::byte> bytes = desc.defaults;
        if (const void *const now = store.Get(entity, type))
        {
            std::memcpy(bytes.data(), now, bytes.size());
        }
        if (const std::vector<std::string> wrong = SetFromJson(desc, value, bytes); !wrong.empty())
        {
            std::string all;
            for (const std::string &one : wrong)
            {
                all += (all.empty() ? "" : "; ") + one;
            }
            return std::unexpected(all);
        }
        store.Set(entity, type, bytes);
        return {};
    }
}

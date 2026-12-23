#include "engine/ecs/EntityTypes.hpp"

#include <algorithm>
#include <bit>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>

namespace N2Engine::ECS
{
    std::size_t FieldSize(const FieldKind kind)
    {
        switch (kind)
        {
        case FieldKind::Bool:
            return 1;
        case FieldKind::Int:
        case FieldKind::Float:
            return 4;
        case FieldKind::Vector2:
        case FieldKind::Entity:
            return 8;
        case FieldKind::Vector3:
            return 12;
        case FieldKind::Vector4:
        case FieldKind::Quaternion:
        case FieldKind::Color:
            return 16;
        }
        throw std::invalid_argument("not a field kind");
    }

    std::size_t FieldAlignment(const FieldKind kind)
    {
        return kind == FieldKind::Bool ? 1 : 4;
    }

    namespace
    {
        struct Registry
        {
            std::shared_mutex mutex;
            std::deque<ComponentDesc> types; // a deque: a description never moves
            std::map<std::string, std::uint32_t, std::less<>> byName;
        };

        Registry &TheRegistry()
        {
            static Registry registry;
            return registry;
        }

        void Check(const ComponentDesc &desc)
        {
            const auto refuse = [&desc](const std::string &why)
            {
                throw std::invalid_argument(std::format("entity component '{}': {}", desc.name, why));
            };
            if (desc.name.empty())
            {
                refuse("it has no name");
            }
            if (desc.size == 0 || desc.size > ComponentTypes::kMaxSize)
            {
                refuse(std::format("its size is {}, not 1 to {} bytes", desc.size, ComponentTypes::kMaxSize));
            }
            if (!std::has_single_bit(desc.alignment) || desc.alignment > ComponentTypes::kMaxAlignment ||
                desc.size % desc.alignment != 0)
            {
                refuse(std::format("an alignment of {} does not fit its size of {}", desc.alignment, desc.size));
            }
            if (!desc.defaults.empty() && desc.defaults.size() != desc.size)
            {
                refuse(std::format("its defaults are {} bytes, not {}", desc.defaults.size(), desc.size));
            }
            std::vector<const FieldDesc *> byOffset;
            for (const FieldDesc &field : desc.fields)
            {
                const std::size_t size = FieldSize(field.kind);
                if (field.name.empty())
                {
                    refuse("a field has no name");
                }
                if (std::ranges::count(desc.fields, field.name, &FieldDesc::name) > 1)
                {
                    refuse(std::format("two fields are called '{}'", field.name));
                }
                if (field.offset > desc.size || size > desc.size - field.offset)
                {
                    refuse(std::format("field '{}' reaches outside it", field.name));
                }
                if (field.offset % FieldAlignment(field.kind) != 0 || FieldAlignment(field.kind) > desc.alignment)
                {
                    refuse(std::format("field '{}' is misaligned", field.name));
                }
                byOffset.push_back(&field);
            }
            std::ranges::sort(byOffset, {}, &FieldDesc::offset);
            for (std::size_t i = 1; i < byOffset.size(); ++i)
            {
                if (byOffset[i - 1]->offset + FieldSize(byOffset[i - 1]->kind) > byOffset[i]->offset)
                {
                    refuse(std::format("fields '{}' and '{}' overlap", byOffset[i - 1]->name, byOffset[i]->name));
                }
            }
        }

        bool Same(const ComponentDesc &a, const ComponentDesc &b)
        {
            return a.size == b.size && a.alignment == b.alignment && a.defaults == b.defaults &&
                   std::ranges::equal(a.fields, b.fields, [](const FieldDesc &x, const FieldDesc &y)
                   {
                       return x.name == y.name && x.kind == y.kind && x.offset == y.offset;
                   });
        }
    }

    ComponentId ComponentTypes::Register(ComponentDesc desc)
    {
        Check(desc);
        desc.defaults.resize(desc.size); // empty: zeros
        Registry &registry = TheRegistry();
        const std::unique_lock lock(registry.mutex);
        if (const auto it = registry.byName.find(desc.name); it != registry.byName.end())
        {
            if (!Same(registry.types[it->second], desc))
            {
                throw std::invalid_argument(
                    std::format("entity component '{}': the name is taken by a type with another layout", desc.name));
            }
            return ComponentId{it->second};
        }
        const auto index = static_cast<std::uint32_t>(registry.types.size());
        registry.byName.emplace(desc.name, index);
        registry.types.push_back(std::move(desc));
        return ComponentId{index};
    }

    ComponentId ComponentTypes::Find(const std::string_view name)
    {
        Registry &registry = TheRegistry();
        const std::shared_lock lock(registry.mutex);
        const auto it = registry.byName.find(name);
        return it == registry.byName.end() ? ComponentId{} : ComponentId{it->second};
    }

    const ComponentDesc &ComponentTypes::Get(const ComponentId id)
    {
        Registry &registry = TheRegistry();
        const std::shared_lock lock(registry.mutex);
        if (id.index >= registry.types.size())
        {
            throw std::out_of_range("not a registered entity component");
        }
        return registry.types[id.index];
    }
}

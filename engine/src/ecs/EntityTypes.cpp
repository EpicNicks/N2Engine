#include "engine/ecs/EntityTypes.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <utility>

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
        case FieldKind::Asset:
            return 16;
        }
        throw std::invalid_argument("not a field kind");
    }

    std::size_t FieldAlignment(const FieldKind kind)
    {
        return kind == FieldKind::Bool || kind == FieldKind::Asset ? 1 : 4;
    }

    namespace
    {
        constexpr std::array<std::pair<std::string_view, FieldKind>, 10> kKindNames{{
            {"bool", FieldKind::Bool}, {"int", FieldKind::Int}, {"float", FieldKind::Float},
            {"vector2", FieldKind::Vector2}, {"vector3", FieldKind::Vector3}, {"vector4", FieldKind::Vector4},
            {"quaternion", FieldKind::Quaternion}, {"color", FieldKind::Color}, {"entity", FieldKind::Entity},
            {"asset", FieldKind::Asset}}};
    }

    std::string_view FieldKindName(const FieldKind kind)
    {
        const auto found = std::ranges::find(kKindNames, kind, &std::pair<std::string_view, FieldKind>::second);
        return found != kKindNames.end() ? found->first : "";
    }

    std::optional<FieldKind> FieldKindCalled(const std::string_view name)
    {
        const auto found = std::ranges::find(kKindNames, name, &std::pair<std::string_view, FieldKind>::first);
        return found != kKindNames.end() ? std::optional(found->second) : std::nullopt;
    }

    ComponentDesc LayOut(std::string name, std::vector<FieldDesc> fields)
    {
        std::ranges::sort(fields, {}, [](const FieldDesc &field)
                          { return std::pair(FieldAlignment(field.kind) == 1, std::string_view(field.name)); });
        ComponentDesc desc;
        desc.name = std::move(name);
        for (FieldDesc &field : fields)
        {
            field.offset = desc.size;
            desc.size += FieldSize(field.kind);
            desc.alignment = std::max(desc.alignment, FieldAlignment(field.kind));
        }
        desc.size = std::max<std::size_t>((desc.size + desc.alignment - 1) / desc.alignment * desc.alignment, 1);
        desc.defaults.assign(desc.size, std::byte{0});
        for (const FieldDesc &field : fields)
        {
            if (field.kind == FieldKind::Quaternion)
            {
                const float one = 1.0f;
                std::memcpy(desc.defaults.data() + field.offset + 3 * sizeof(float), &one, sizeof(one));
            }
        }
        desc.fields = std::move(fields);
        return desc;
    }

    const char *FieldLetters(const FieldKind kind)
    {
        switch (kind)
        {
        case FieldKind::Vector2:
            return "xy";
        case FieldKind::Vector3:
            return "xyz";
        case FieldKind::Vector4:
        case FieldKind::Quaternion:
            return "xyzw";
        case FieldKind::Color:
            return "rgba";
        default:
            return "";
        }
    }

    const FieldDesc *WholeField(const ComponentDesc &desc)
    {
        const bool whole =
            desc.fields.size() == 1 && desc.fields[0].name == "value" && *FieldLetters(desc.fields[0].kind) != '\0';
        return whole ? &desc.fields[0] : nullptr;
    }

    std::size_t FieldNumbers(const FieldKind kind)
    {
        switch (kind)
        {
        case FieldKind::Bool:
        case FieldKind::Int:
            return 1;
        case FieldKind::Entity:
        case FieldKind::Asset:
            return 0;
        default:
            return FieldSize(kind) / sizeof(float);
        }
    }

    void LoadField(const FieldKind kind, const void *field, const std::span<double, 4> numbers)
    {
        if (kind == FieldKind::Bool)
        {
            numbers[0] = *static_cast<const unsigned char *>(field) != 0 ? 1.0 : 0.0;
            return;
        }
        if (kind == FieldKind::Int)
        {
            std::int32_t value = 0;
            std::memcpy(&value, field, sizeof(value));
            numbers[0] = value;
            return;
        }
        std::array<float, 4> values{};
        const std::size_t count = FieldNumbers(kind);
        std::memcpy(values.data(), field, count * sizeof(float));
        std::copy_n(values.begin(), count, numbers.begin());
    }

    bool StoreField(const FieldKind kind, void *field, const std::span<const double, 4> numbers)
    {
        const std::size_t count = FieldNumbers(kind);
        std::array<float, 4> values{};
        for (std::size_t i = 0; i < count; ++i)
        {
            if (!(std::abs(numbers[i]) <= static_cast<double>(std::numeric_limits<float>::max())))
            {
                return false;
            }
            values[i] = static_cast<float>(numbers[i]);
        }
        if (kind == FieldKind::Bool)
        {
            *static_cast<unsigned char *>(field) = numbers[0] != 0.0 ? 1 : 0;
        }
        else if (kind == FieldKind::Int)
        {
            using Limits = std::numeric_limits<std::int32_t>;
            const auto value = static_cast<std::int32_t>(
                std::clamp(std::trunc(numbers[0]), static_cast<double>(Limits::min()), static_cast<double>(Limits::max())));
            std::memcpy(field, &value, sizeof(value));
        }
        else
        {
            std::memcpy(field, values.data(), count * sizeof(float));
        }
        return true;
    }

    namespace
    {
        struct Registry
        {
            std::shared_mutex mutex;
            std::deque<ComponentDesc> types; // a deque: a description never moves
            std::map<std::string, std::uint32_t, std::less<>> byName;
            std::uint64_t redefinitions = 0;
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

        bool SameLayout(const ComponentDesc &a, const ComponentDesc &b)
        {
            return a.size == b.size && a.alignment == b.alignment &&
                   std::ranges::equal(a.fields, b.fields, [](const FieldDesc &x, const FieldDesc &y)
                   {
                       return x.name == y.name && x.kind == y.kind && x.offset == y.offset;
                   });
        }

        bool Same(const ComponentDesc &a, const ComponentDesc &b)
        {
            return SameLayout(a, b) && a.defaults == b.defaults;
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

    ComponentId ComponentTypes::Redefine(ComponentDesc desc)
    {
        Check(desc);
        desc.defaults.resize(desc.size);
        Registry &registry = TheRegistry();
        const std::unique_lock lock(registry.mutex);
        ++registry.redefinitions;
        const auto it = registry.byName.find(desc.name);
        if (it != registry.byName.end() && SameLayout(registry.types[it->second], desc))
        {
            // In place: somebody may hold the description
            std::ranges::copy(desc.defaults, registry.types[it->second].defaults.begin());
            return ComponentId{it->second};
        }
        const auto index = static_cast<std::uint32_t>(registry.types.size());
        registry.byName.insert_or_assign(desc.name, index);
        registry.types.push_back(std::move(desc));
        return ComponentId{index};
    }

    std::vector<ComponentId> ComponentTypes::All()
    {
        Registry &registry = TheRegistry();
        const std::shared_lock lock(registry.mutex);
        std::vector<ComponentId> all;
        for (const auto &[name, index] : registry.byName)
        {
            all.push_back(ComponentId{index});
        }
        return all;
    }

    std::uint64_t ComponentTypes::Redefinitions()
    {
        Registry &registry = TheRegistry();
        const std::shared_lock lock(registry.mutex);
        return registry.redefinitions;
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

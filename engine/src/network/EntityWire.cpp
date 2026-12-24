#include "EntityWire.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/network/NetworkHash.hpp"
#include "engine/network/ReplicationCodec.hpp"

namespace N2Engine::Network::EntityWire
{
    using ECS::FieldKind;

    namespace
    {
        constexpr double kMaxSteps = 2147483647.0;
        constexpr float kHalfRoot = 0.70710678f;

        std::size_t MaxBytes(const Field &field)
        {
            switch (field.kind)
            {
            case FieldKind::Bool:
                return 1;
            case FieldKind::Int:
            case FieldKind::Entity:
                return 5;
            case FieldKind::Quaternion:
                return 4;
            case FieldKind::Color:
            case FieldKind::Asset:
                return 17;
            default:
                return ECS::FieldNumbers(field.kind) * (field.step > 0.0f ? 5 : 4);
            }
        }

        void Finish(Type &type)
        {
            for (const Field &field : type.fields)
            {
                type.hasEntities = type.hasEntities || field.kind == FieldKind::Entity;
                type.maxBytes += MaxBytes(field);
            }
        }

        template <typename T>
        Type Known(const std::initializer_list<const char *> only = {})
        {
            const ECS::ComponentId id = ECS::IdOf<T>();
            const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(id);
            Type type{.name = desc.name, .component = id, .size = desc.size};
            for (const ECS::FieldDesc &field : desc.fields)
            {
                if (only.size() == 0 || std::ranges::any_of(only, [&](const char *name) { return field.name == name; }))
                {
                    const bool place = type.name == "Position" || (type.name == "Parent" && field.name == "position");
                    type.fields.push_back({field.kind, field.offset, place ? kEntityPlaceStep : 0.0f});
                }
            }
            Finish(type);
            return type;
        }

        float LoadFloat(const std::byte *from)
        {
            float value;
            std::memcpy(&value, from, sizeof(value));
            return std::isfinite(value) ? value : 0.0f;
        }

        void WriteNumber(WireWriter &writer, const float value, const float step)
        {
            if (step > 0.0f)
            {
                const double steps = std::clamp(static_cast<double>(value) / static_cast<double>(step), -kMaxSteps, kMaxSteps);
                writer.ZigZag(std::llround(steps));
            }
            else
            {
                writer.U32(std::bit_cast<std::uint32_t>(value));
            }
        }

        bool ReadNumber(N2Net::ByteReader &reader, const float step, float &value)
        {
            if (step > 0.0f)
            {
                std::int64_t steps = 0;
                if (!ReadZigZag(reader, steps) || std::abs(static_cast<double>(steps)) > kMaxSteps)
                {
                    return false;
                }
                value = static_cast<float>(static_cast<double>(steps) * static_cast<double>(step));
            }
            else
            {
                value = std::bit_cast<float>(reader.U32());
            }
            return !reader.Failed() && std::isfinite(value);
        }

        /// The largest of the four by its place, the others in 10 bits each
        std::uint32_t PackTurn(const std::array<float, 4> &turn)
        {
            float length = 0.0f;
            std::size_t largest = 3;
            for (std::size_t i = 0; i < 4; ++i)
            {
                length += turn[i] * turn[i];
                largest = std::abs(turn[i]) > std::abs(turn[largest]) ? i : largest;
            }
            length = std::sqrt(length);
            if (!std::isfinite(length) || length < 1e-12f)
            {
                return PackTurn({0.0f, 0.0f, 0.0f, 1.0f});
            }
            const float scale = (turn[largest] < 0.0f ? -1.0f : 1.0f) / length;
            std::uint32_t packed = static_cast<std::uint32_t>(largest);
            for (std::size_t i = 0, shift = 2; i < 4; ++i)
            {
                if (i != largest)
                {
                    // An even number of steps, so that 0 is one of them and what is not turned stays so
                    const float part = std::clamp(turn[i] * scale / kHalfRoot, -1.0f, 1.0f);
                    packed |= static_cast<std::uint32_t>(std::lround(part * 511.0f) + 511) << shift;
                    shift += 10;
                }
            }
            return packed;
        }

        bool UnpackTurn(const std::uint32_t packed, std::array<float, 4> &turn)
        {
            const std::size_t largest = packed & 3u;
            float left = 1.0f;
            for (std::size_t i = 0, shift = 2; i < 4; ++i)
            {
                if (i != largest)
                {
                    const std::uint32_t part = packed >> shift & 1023u;
                    if (part > 1022u)
                    {
                        return false;
                    }
                    turn[i] = (static_cast<float>(part) - 511.0f) / 511.0f * kHalfRoot;
                    left -= turn[i] * turn[i];
                    shift += 10;
                }
            }
            turn[largest] = std::sqrt(std::max(left, 0.0f));
            float length = 0.0f;
            for (const float part : turn)
            {
                length += part * part;
            }
            length = std::sqrt(length);
            for (float &part : turn)
            {
                part /= length; // at least a half: the largest of what a sender packs, or the others when they are too long
            }
            return std::isfinite(length) && length > 0.5f;
        }

        std::uint32_t NamesHash(const ECS::ComponentDesc &desc)
        {
            Fnv1a64 hash;
            for (const ECS::FieldDesc &field : desc.fields)
            {
                hash.String(field.name);
            }
            const std::uint64_t value = hash.Value();
            return static_cast<std::uint32_t>(value ^ value >> 32);
        }

        bool Printable(const std::string_view text)
        {
            return std::ranges::all_of(text, [](const char c) { return c >= 0x20 && c <= 0x7E; });
        }
    }

    const std::array<Type, kFirstOwnType> &BuiltIns()
    {
        static const std::array<Type, kFirstOwnType> types{
            Known<ECS::Networked>({"jump"}), Known<ECS::Position>(), Known<ECS::Rotation>(), Known<ECS::Scale>(),
            Known<ECS::Parent>(), Known<ECS::Look>(), Known<ECS::Sprite>(), Known<ECS::Tint>()};
        return types;
    }

    std::expected<Type, std::string> OwnType(const ECS::ComponentId component, const float step)
    {
        const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(component);
        if (desc.name.size() > kMaxEntityTypeName || !Printable(desc.name))
        {
            return std::unexpected(std::format("'{}' cannot be sent: its name is over {} letters or not plain ASCII", desc.name,
                                               kMaxEntityTypeName));
        }
        if (desc.fields.empty() || desc.fields.size() > kMaxEntityTypeFields)
        {
            return std::unexpected(std::format("'{}' cannot be sent: it has {} fields, not 1 to {}", desc.name, desc.fields.size(),
                                               kMaxEntityTypeFields));
        }
        Type type{.name = desc.name, .component = component, .size = desc.size};
        for (const ECS::FieldDesc &field : desc.fields)
        {
            type.fields.push_back({field.kind, field.offset, step});
        }
        Finish(type);
        if (type.maxBytes > kMaxEntityTypeBytes)
        {
            return std::unexpected(std::format("'{}' cannot be sent: it can take {} bytes, more than {}", desc.name, type.maxBytes,
                                               kMaxEntityTypeBytes));
        }
        return type;
    }

    void Write(const Type &type, const std::byte *component, const NumberOf &numberOf, std::vector<std::uint8_t> &out)
    {
        WireWriter writer(out);
        for (const Field &field : type.fields)
        {
            const std::byte *const at = component + field.offset;
            switch (field.kind)
            {
            case FieldKind::Bool:
                writer.U8(*at != std::byte{0} ? 1 : 0);
                break;
            case FieldKind::Int:
            {
                std::int32_t value;
                std::memcpy(&value, at, sizeof(value));
                writer.ZigZag(value);
                break;
            }
            case FieldKind::Entity:
            {
                ECS::Entity entity;
                std::memcpy(&entity, at, sizeof(entity));
                writer.Varint(entity ? numberOf(entity) : 0);
                break;
            }
            case FieldKind::Asset:
            {
                std::array<std::uint8_t, 16> bytes;
                std::memcpy(bytes.data(), at, bytes.size());
                const bool some = std::ranges::any_of(bytes, [](const std::uint8_t byte) { return byte != 0; });
                writer.U8(some ? 1 : 0);
                if (some)
                {
                    writer.Bytes(bytes);
                }
                break;
            }
            case FieldKind::Quaternion:
                writer.U32(PackTurn({LoadFloat(at), LoadFloat(at + 4), LoadFloat(at + 8), LoadFloat(at + 12)}));
                break;
            case FieldKind::Color:
            {
                const std::array colour{LoadFloat(at), LoadFloat(at + 4), LoadFloat(at + 8), LoadFloat(at + 12)};
                const bool plain = std::ranges::all_of(colour, [](const float c) { return c >= 0.0f && c <= 1.0f; });
                writer.U8(plain ? 0 : 1);
                for (const float c : colour)
                {
                    if (plain)
                    {
                        writer.U8(static_cast<std::uint8_t>(std::lround(c * 255.0f)));
                    }
                    else
                    {
                        WriteNumber(writer, c, 0.0f);
                    }
                }
                break;
            }
            default:
                for (std::size_t i = 0; i < ECS::FieldNumbers(field.kind); ++i)
                {
                    WriteNumber(writer, LoadFloat(at + 4 * i), field.step);
                }
            }
        }
    }

    bool Read(const Type &type, const std::uint8_t index, N2Net::ByteReader &reader, std::byte *const component,
              std::vector<Link> &links)
    {
        const auto store = [&](const Field &field, const void *value, const std::size_t size, const std::size_t further = 0)
        {
            if (component != nullptr)
            {
                std::memcpy(component + field.offset + further, value, size);
            }
        };
        for (const Field &field : type.fields)
        {
            switch (field.kind)
            {
            case FieldKind::Bool:
            {
                const std::uint8_t value = reader.U8();
                if (value > 1)
                {
                    return false;
                }
                store(field, &value, 1);
                break;
            }
            case FieldKind::Int:
            {
                std::int64_t value = 0;
                if (!ReadZigZag(reader, value) || value != static_cast<std::int32_t>(value))
                {
                    return false;
                }
                const auto narrow = static_cast<std::int32_t>(value);
                store(field, &narrow, sizeof(narrow));
                break;
            }
            case FieldKind::Entity:
            {
                std::uint64_t target = 0;
                if (!ReadVarint(reader, target) || target > kMaxEntityNumber)
                {
                    return false;
                }
                if (component != nullptr)
                {
                    links.push_back({index, static_cast<std::uint16_t>(field.offset), static_cast<std::uint32_t>(target)});
                }
                break;
            }
            case FieldKind::Asset:
            {
                const std::uint8_t some = reader.U8();
                if (some > 1)
                {
                    return false;
                }
                std::array<std::uint8_t, 16> bytes{};
                if (some == 1)
                {
                    const auto given = reader.Bytes(bytes.size());
                    std::ranges::copy(given, bytes.begin());
                }
                store(field, bytes.data(), bytes.size());
                break;
            }
            case FieldKind::Quaternion:
            {
                std::array<float, 4> turn{};
                if (!UnpackTurn(reader.U32(), turn))
                {
                    return false;
                }
                store(field, turn.data(), sizeof(turn));
                break;
            }
            case FieldKind::Color:
            {
                const std::uint8_t form = reader.U8();
                if (form > 1)
                {
                    return false;
                }
                std::array<float, 4> colour{};
                for (float &c : colour)
                {
                    if (form == 0)
                    {
                        c = static_cast<float>(reader.U8()) / 255.0f;
                    }
                    else if (!ReadNumber(reader, 0.0f, c))
                    {
                        return false;
                    }
                }
                store(field, colour.data(), sizeof(colour));
                break;
            }
            default:
                for (std::size_t i = 0; i < ECS::FieldNumbers(field.kind); ++i)
                {
                    float value = 0.0f;
                    if (!ReadNumber(reader, field.step, value))
                    {
                        return false;
                    }
                    store(field, &value, sizeof(value), 4 * i);
                }
            }
            if (reader.Failed())
            {
                return false;
            }
        }
        return true;
    }

    std::vector<std::uint8_t> EncodeType(const std::uint8_t index, const Type &type, const float step)
    {
        std::vector<std::uint8_t> out;
        WireWriter writer(out);
        writer.U8(kEntityTypeType);
        writer.U8(index);
        writer.U8(static_cast<std::uint8_t>(type.name.size()));
        writer.Bytes({reinterpret_cast<const std::uint8_t *>(type.name.data()), type.name.size()});
        writer.U32(std::bit_cast<std::uint32_t>(step));
        writer.U32(NamesHash(ECS::ComponentTypes::Get(type.component)));
        writer.U8(static_cast<std::uint8_t>(type.fields.size()));
        for (const Field &field : type.fields)
        {
            writer.U8(static_cast<std::uint8_t>(field.kind));
        }
        return out;
    }

    std::optional<TypeMessage> DecodeType(const std::span<const std::uint8_t> message)
    {
        N2Net::ByteReader reader(message);
        TypeMessage type;
        if (reader.U8() != kEntityTypeType)
        {
            return std::nullopt;
        }
        type.index = reader.U8();
        const std::size_t length = reader.U8();
        if (type.index < kFirstOwnType || type.index >= kMaxEntityTypes || length == 0 || length > kMaxEntityTypeName)
        {
            return std::nullopt;
        }
        const auto name = reader.Bytes(length);
        type.name.assign(name.begin(), name.end());
        type.step = std::bit_cast<float>(reader.U32());
        type.names = reader.U32();
        const std::size_t fields = reader.U8();
        if (!Printable(type.name) || !std::isfinite(type.step) || type.step < 0.0f || fields == 0 || fields > kMaxEntityTypeFields)
        {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < fields; ++i)
        {
            const std::uint8_t kind = reader.U8();
            if (kind > static_cast<std::uint8_t>(FieldKind::Asset))
            {
                return std::nullopt;
            }
            type.kinds.push_back(static_cast<FieldKind>(kind));
        }
        if (reader.Failed() || reader.Remaining() != 0)
        {
            return std::nullopt;
        }
        return type;
    }

    Type Resolve(const TypeMessage &message)
    {
        Type type{.name = message.name};
        for (const FieldKind kind : message.kinds)
        {
            type.fields.push_back({kind, 0, message.step});
        }
        Finish(type);
        const ECS::ComponentId id = ECS::ComponentTypes::Find(message.name);
        if (!id.IsValid())
        {
            return type;
        }
        const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(id);
        if (NamesHash(desc) != message.names ||
            !std::ranges::equal(desc.fields, message.kinds, {}, [](const ECS::FieldDesc &field) { return field.kind; }))
        {
            return type;
        }
        for (std::size_t i = 0; i < desc.fields.size(); ++i)
        {
            type.fields[i].offset = desc.fields[i].offset;
        }
        type.component = id;
        type.size = desc.size;
        return type;
    }
}

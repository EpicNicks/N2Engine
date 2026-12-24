#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/ecs/EntityTypes.hpp"
#include "engine/network/EntityReplication.hpp"
#include "engine/network/n2net/ByteIO.hpp"

// How components of entities travel (docs/netcode.html#entities-wire). Integers and varints as in ReplicationCodec.hpp.

namespace N2Engine::Network::EntityWire
{
    /// The types both ends know by the wire version. A session's own begin at kFirstOwnType.
    enum BuiltIn : std::uint8_t
    {
        kNetworked, ///< its `jump` alone
        kPosition,
        kRotation,
        kScale,
        kParent,
        kLook,
        kSprite,
        kTint,
        kFirstOwnType,
    };
    /// Where an entity is: Parent instead of the other three for one that has it
    inline constexpr std::uint32_t kWorldPlace = 1u << kPosition | 1u << kRotation | 1u << kScale;
    inline constexpr std::uint32_t kPlace = kWorldPlace | 1u << kParent;

    struct Field
    {
        ECS::FieldKind kind = ECS::FieldKind::Float;
        std::size_t offset = 0; ///< in the component here
        float step = 0.0f;      ///< above 0: its numbers are whole multiples of this. 0: they are floats.
    };

    struct Type
    {
        std::string name;
        std::vector<Field> fields{};
        ECS::ComponentId component{}; ///< invalid: this side has none like it, and its values are read and dropped
        std::size_t size = 0;
        bool hasEntities = false;
        std::size_t maxBytes = 0; ///< on the wire
    };

    [[nodiscard]] const std::array<Type, kFirstOwnType> &BuiltIns();
    /// A component of the game's. `step`: see Field. The error says why it cannot be sent.
    [[nodiscard]] std::expected<Type, std::string> OwnType(ECS::ComponentId component, float step);

    /// The number that an entity has in the session, 0 for none
    using NumberOf = std::function<std::uint32_t(ECS::Entity)>;
    /// Appends the component. A number that is not finite goes as 0.
    void Write(const Type &type, const std::byte *component, const NumberOf &numberOf, std::vector<std::uint8_t> &out);

    /// An Entity field that was read: which one it means
    struct Link
    {
        std::uint8_t type = 0;
        std::uint16_t offset = 0;
        std::uint32_t target = 0;
    };
    /// Reads a component into `component`, or past it when that is null. Entity fields are left as they are and go to `links`
    /// (with `index` for their type). False when the bytes are not one.
    [[nodiscard]] bool Read(const Type &type, std::uint8_t index, N2Net::ByteReader &reader, std::byte *component,
                            std::vector<Link> &links);

    /// 0x21, reliable: u8 index, u8 length and name, f32 step, u32 hash of the field names, u8 how many fields and a u8 kind each
    [[nodiscard]] std::vector<std::uint8_t> EncodeType(std::uint8_t index, const Type &type, float step);
    struct TypeMessage
    {
        std::uint8_t index = 0;
        std::string name;
        float step = 0.0f;
        std::uint32_t names = 0;
        std::vector<ECS::FieldKind> kinds;
    };
    [[nodiscard]] std::optional<TypeMessage> DecodeType(std::span<const std::uint8_t> message);
    /// The type of a message as this side has it now: with its component when that has the same fields
    [[nodiscard]] Type Resolve(const TypeMessage &message);

    enum Kind : std::uint8_t
    {
        kGone,   ///< the client has it no longer
        kUpdate, ///< these components have new values
        kWhole,  ///< it has these components, and none of the others that are sent
    };
}

#pragma once

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace N2Engine::ECS
{
    /// A handle to an entity: a slot and the slot's generation, so the handle of a destroyed entity is never mistaken
    /// for the one that has its slot now. The default one names nothing.
    struct Entity
    {
        std::uint32_t slot = 0;
        std::uint32_t generation = 0; ///< from 1; 0 is no entity

        [[nodiscard]] explicit operator bool() const { return generation != 0; }
        auto operator<=>(const Entity &) const = default;
    };
    static_assert(sizeof(Entity) == 8);

    /// What a component's field holds. In memory: Bool is one byte, Int a std::int32_t, Entity an Entity, Asset the 16
    /// bytes of a UUID, and the others are 1 to 4 floats in the order of the letters. New kinds go last: a late joiner is sent
    /// the number.
    enum class FieldKind : std::uint8_t
    {
        Bool,
        Int,
        Float,
        Vector2,    ///< x, y
        Vector3,    ///< x, y, z
        Vector4,    ///< x, y, z, w
        Quaternion, ///< x, y, z, w
        Color,      ///< r, g, b, a
        Entity,
        Asset, ///< an asset by its UUID, zeros for none (Math::UUID, IO::AssetIdFromText)
    };
    [[nodiscard]] std::size_t FieldSize(FieldKind kind);
    [[nodiscard]] std::size_t FieldAlignment(FieldKind kind);
    /// What a Lua file calls the kind: "float", "vector3", "asset"
    [[nodiscard]] std::string_view FieldKindName(FieldKind kind);
    [[nodiscard]] std::optional<FieldKind> FieldKindCalled(std::string_view name);

    /// The names of a field's numbers, one letter each: "xyz", "rgba"; "" for a kind that is one value
    [[nodiscard]] const char *FieldLetters(FieldKind kind);
    /// How many numbers make up a field of the kind, 1 to 4; 0 for Entity and Asset
    [[nodiscard]] std::size_t FieldNumbers(FieldKind kind);
    /// A field as numbers, in the order of its letters (a Bool is 0 or 1). `field` points at the field itself. Not for Entity and
    /// Asset.
    void LoadField(FieldKind kind, const void *field, std::span<double, 4> numbers);
    /// Back again: an Int is cut to a whole number and to its range. Returns false, writing nothing, when a number is not
    /// finite as a float.
    bool StoreField(FieldKind kind, void *field, std::span<const double, 4> numbers);

    struct FieldDesc
    {
        std::string name;
        FieldKind kind = FieldKind::Float;
        std::size_t offset = 0; ///< from the start of the component
    };

    /// A kind of data an entity can have: a plain block of bytes and what is in it.
    struct ComponentDesc
    {
        std::string name;
        std::size_t size = 0;
        std::size_t alignment = 1;
        std::vector<FieldDesc> fields{};
        /// What a new one holds: `size` bytes, or empty for zeros
        std::vector<std::byte> defaults{};
    };

    /// The one field of a component that is written without its name, such as Position: it is called "value" and has letters.
    /// Null for the others.
    [[nodiscard]] const FieldDesc *WholeField(const ComponentDesc &desc);

    /// A description of these fields, whose offsets are filled in here: by name, those without alignment last, so the order they
    /// are given in means nothing. The defaults are zeros, and no turn for a Quaternion.
    [[nodiscard]] ComponentDesc LayOut(std::string name, std::vector<FieldDesc> fields);

    /// A registered component type, for as long as the process runs. The number depends on the order of registration, so
    /// it is not written anywhere: the name is what a file or another machine knows a type by.
    struct ComponentId
    {
        std::uint32_t index = 0xFFFFFFFFu;

        [[nodiscard]] bool IsValid() const { return index != 0xFFFFFFFFu; }
        auto operator<=>(const ComponentId &) const = default;
    };

    /// The component types of the process. Safe to use from any thread.
    namespace ComponentTypes
    {
        inline constexpr std::size_t kMaxSize = 1024;
        inline constexpr std::size_t kMaxAlignment = 16;

        /// Adds a type. One that is registered already, the same in every part, gives the id it has. Throws
        /// std::invalid_argument, saying what is wrong, for a name that is taken by a different layout, an empty name, a
        /// size of 0 or over kMaxSize, an alignment that is no power of two up to kMaxAlignment or does not divide the
        /// size, defaults of another size, or fields that are misaligned, reach outside, overlap or share a name.
        ComponentId Register(ComponentDesc desc);
        /// An invalid id when there is none
        [[nodiscard]] ComponentId Find(std::string_view name);
        /// Every type a name means, by name
        [[nodiscard]] std::vector<ComponentId> All();
        /// As Register, but for a type whose description can change while the program runs (Lua's, by a hot reload). Other
        /// defaults replace those there are. With other fields it becomes another type: the name means that one from then
        /// on, and entities that have the old one keep it under its old id. Not while systems run.
        ComponentId Redefine(ComponentDesc desc);
        /// How often Redefine changed something: whoever keeps values of a type by name asks whether they are still right
        [[nodiscard]] std::uint64_t Redefinitions();
        /// The description, which never moves. Throws std::out_of_range for an id that Register did not give.
        [[nodiscard]] const ComponentDesc &Get(ComponentId id);
    }

    /// What a C++ struct must be to be a component: bytes that may be copied and forgotten
    template <typename T>
    concept ComponentStruct = std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T> &&
                              std::is_standard_layout_v<T> && std::is_default_constructible_v<T> &&
                              !std::is_empty_v<T> && requires {
                                  { T::Describe() } -> std::same_as<ComponentDesc>;
                              };

    /// The id of a C++ component struct, registered on first use from its `static ComponentDesc Describe()` (a name and
    /// fields: size, alignment and defaults are filled in from the struct)
    template <ComponentStruct T>
    [[nodiscard]] ComponentId IdOf()
    {
        static const ComponentId id = [] {
            ComponentDesc desc = T::Describe();
            desc.size = sizeof(T);
            desc.alignment = alignof(T);
            const T fresh{};
            const auto bytes = std::as_bytes(std::span<const T, 1>(&fresh, 1));
            desc.defaults.assign(sizeof(T), std::byte{0});
            // Field by field, so what is between them is zero and not whatever the compiler left there
            for (const FieldDesc &field : desc.fields)
            {
                for (std::size_t i = field.offset; i < field.offset + FieldSize(field.kind) && i < sizeof(T); ++i)
                {
                    desc.defaults[i] = bytes[i];
                }
            }
            return ComponentTypes::Register(std::move(desc));
        }();
        return id;
    }
}

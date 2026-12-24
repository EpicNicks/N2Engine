// The Lua side of entities (docs/entities.html#crowd): the Crowd component.

#include "engine/scripting/bindings/LuaBindings.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector2.hpp>
#include <math/Vector3.hpp>
#include <math/Vector4.hpp>

#include "LuaEnumNames.hpp"
#include "engine/common/Color.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/EntityTypes.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        [[noreturn]] void Raise(const std::string_view caller, const std::string &message)
        {
            throw std::runtime_error(std::format("{}: {}", caller, message));
        }

        /// A Lua value as the numbers of a field, or nullopt for one of another type
        std::optional<std::array<double, 4>> NumbersOf(const ECS::FieldKind kind, const sol::object &value)
        {
            using ECS::FieldKind;
            switch (kind)
            {
            case FieldKind::Bool:
                return value.is<bool>() ? std::optional(std::array{value.as<bool>() ? 1.0 : 0.0, 0.0, 0.0, 0.0})
                                        : std::nullopt;
            case FieldKind::Int:
            case FieldKind::Float:
                return value.get_type() == sol::type::number ? std::optional(std::array{value.as<double>(), 0.0, 0.0, 0.0})
                                                             : std::nullopt;
            case FieldKind::Vector2:
                if (value.is<Math::Vector2>())
                {
                    const auto &v = value.as<const Math::Vector2 &>();
                    return std::array<double, 4>{v.x, v.y, 0.0, 0.0};
                }
                return std::nullopt;
            case FieldKind::Vector3:
                if (value.is<Math::Vector3>())
                {
                    const auto &v = value.as<const Math::Vector3 &>();
                    return std::array<double, 4>{v.x, v.y, v.z, 0.0};
                }
                return std::nullopt;
            case FieldKind::Vector4:
                if (value.is<Math::Vector4>())
                {
                    const auto &v = value.as<const Math::Vector4 &>();
                    return std::array<double, 4>{v.x, v.y, v.z, v.w};
                }
                return std::nullopt;
            case FieldKind::Quaternion:
                if (value.is<Math::Quaternion>())
                {
                    const auto &q = value.as<const Math::Quaternion &>();
                    return std::array<double, 4>{q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
                }
                return std::nullopt;
            case FieldKind::Color:
                if (value.is<Common::Color>())
                {
                    const auto &c = value.as<const Common::Color &>();
                    return std::array<double, 4>{c.r, c.g, c.b, c.a};
                }
                return std::nullopt;
            case FieldKind::Entity:
                return std::nullopt;
            }
            return std::nullopt;
        }

        /// Writes the fields that `fields` names into a component's bytes; an unknown one or a wrong value is an error
        void ReadFields(const ECS::ComponentDesc &desc, const sol::table &fields, const std::span<std::byte> bytes,
                        const std::string_view caller)
        {
            for (const auto &[key, value] : fields)
            {
                const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : std::string();
                const auto field = std::ranges::find(desc.fields, name, &ECS::FieldDesc::name);
                if (field == desc.fields.end())
                {
                    Raise(caller, std::format("{} has no field '{}'", desc.name, name));
                }
                const auto numbers = NumbersOf(field->kind, value);
                if (!numbers || !ECS::StoreField(field->kind, bytes.data() + field->offset, *numbers))
                {
                    Raise(caller, std::format("{}.{} cannot be that value", desc.name, name));
                }
            }
        }
    }

    void BindEntities(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();
        using Rendering::Crowd;
        using CrowdRef = ComponentRef<Crowd>;
        BindComponentType<Crowd>(
            lua, "Crowd",
            "Spawn", [](const CrowdRef &c, const int count, const sol::optional<Math::Vector3> position)
            {
                return static_cast<std::int64_t>(
                    c.Pin()->Spawn(count, position ? std::optional(*position) : std::nullopt));
            },
            "Clear", Forward<CrowdRef, &Crowd::Clear>(),
            "GetCount", [](const CrowdRef &c) { return static_cast<std::int64_t>(c.Pin()->GetCount()); },
            // What entities spawned from now on start with: a type's name, and the fields to change from its defaults (or
            // from what was set before)
            "SetComponent", [](const CrowdRef &c, const std::string &typeName, const sol::optional<sol::table> &fields)
            {
                constexpr std::string_view caller = "Crowd:SetComponent";
                ECS::RegisterBuiltInTypes();
                const ECS::ComponentId type = ECS::ComponentTypes::Find(typeName);
                if (!type.IsValid())
                {
                    Raise(caller, std::format("there is no entity component '{}'", typeName));
                }
                const auto crowd = c.Pin();
                std::vector<std::byte> value = crowd->GetComponent(type);
                if (fields)
                {
                    ReadFields(ECS::ComponentTypes::Get(type), *fields, value, caller);
                }
                crowd->SetComponent(type, value);
            },

            "SetStartCount", Forward<CrowdRef, &Crowd::SetStartCount>(),
            "GetStartCount", Forward<CrowdRef, &Crowd::GetStartCount>(),
            "SetMaxCount", Forward<CrowdRef, &Crowd::SetMaxCount>(),
            "GetMaxCount", Forward<CrowdRef, &Crowd::GetMaxCount>(),
            "SetArea", Forward<CrowdRef, &Crowd::SetArea>(),
            "GetArea", [](const CrowdRef &c) { return Math::Vector3(c.Pin()->GetArea()); },
            "SetVelocity", Forward<CrowdRef, &Crowd::SetVelocity>(),
            "GetVelocity", [](const CrowdRef &c) { return Math::Vector3(c.Pin()->GetVelocity()); },
            "SetVelocitySpread", Forward<CrowdRef, &Crowd::SetVelocitySpread>(),
            "GetVelocitySpread", [](const CrowdRef &c) { return Math::Vector3(c.Pin()->GetVelocitySpread()); },
            "SetLifetime", Forward<CrowdRef, &Crowd::SetLifetime>(),
            "GetLifetime", Forward<CrowdRef, &Crowd::GetLifetime>(),
            "SetComponents", Forward<CrowdRef, &Crowd::SetComponents>(),
            "GetComponents", [](const CrowdRef &c) { return std::string(c.Pin()->GetComponents()); },
            "SetSeed", Forward<CrowdRef, &Crowd::SetSeed>(),
            "GetSeed", Forward<CrowdRef, &Crowd::GetSeed>(),

            // An image file; nil for the colour alone. One that doesn't load is an error
            "SetTexture", [](const CrowdRef &c, const sol::optional<std::string> path)
            { c.Pin()->SetTexture(path ? LoadTextureOrThrow(*path, "Crowd:SetTexture") : nullptr); },
            "SetColor", Forward<CrowdRef, &Crowd::SetColor>(),
            "GetColor", [](const CrowdRef &c) { return Common::Color(c.Pin()->GetColor()); },
            "SetSize", Forward<CrowdRef, &Crowd::SetSize>(),
            "GetSize", [](const CrowdRef &c) { return Math::Vector2(c.Pin()->GetSize()); },
            // "Camera", "Upright" or "Ground"
            "SetFacing", [](const CrowdRef &c, const std::string &name)
            { c.Pin()->SetFacing(ParseName<Rendering::CrowdFacing>(name, "Crowd:SetFacing")); },
            "GetFacing", [](const CrowdRef &c) { return NameOf(c.Pin()->GetFacing()); },
            // "Cutout", "Alpha" or "Additive"
            "SetBlendMode", [](const CrowdRef &c, const std::string &name)
            { c.Pin()->SetBlendMode(ParseName<Rendering::CrowdBlend>(name, "Crowd:SetBlendMode")); },
            "GetBlendMode", [](const CrowdRef &c) { return NameOf(c.Pin()->GetBlendMode()); },
            "SetSortingOrder", Forward<CrowdRef, &Crowd::SetSortingOrder>(),
            "GetSortingOrder", Forward<CrowdRef, &Crowd::GetSortingOrder>()
        );
    }
}

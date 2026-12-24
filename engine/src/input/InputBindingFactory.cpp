#include "engine/input/InputBindingFactory.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <limits>

#include "engine/input/InputBinding.hpp"
#include "engine/input/InputDevice.hpp"

namespace N2Engine::Input
{
    std::string BindingParseErrorToString(BindingParseError error)
    {
        switch (error)
        {
        case BindingParseError::MissingType: return "missing 'type' field";
        case BindingParseError::InvalidType: return "invalid or unknown binding type";
        case BindingParseError::MissingKey: return "missing 'key' field";
        case BindingParseError::MissingButton: return "missing 'button' field";
        case BindingParseError::MissingAxis: return "missing 'axis' field";
        case BindingParseError::MissingCompositeKeys: return "missing composite direction keys";
        case BindingParseError::InvalidValue: return "unknown key, button or axis name";
        case BindingParseError::InvalidOptionalField:
            return "optional field of the wrong type (gamepadId: non-negative integer or \"any\", deadzone: number, "
                   "invertX/invertY: boolean, direction: Both/Positive/Negative, pressPoint: number 0 to 1)";
        case BindingParseError::MissingChordBinding:
            return "a Chord needs 'modifier' and 'binding' binding objects";
        case BindingParseError::ChordTooDeep:
            return "Chords nest too deeply";
        }
        return "unknown error";
    }

    namespace
    {
        // nlohmann's enum mapping turns an unknown string into the enum's first value (so a typo like
        // "Escpae" silently became Key::Unknown). Accept a name only if it maps back to itself.
        template <typename E>
        bool IsKnownName(const nlohmann::json &value)
        {
            return value.is_string() && nlohmann::json(value.get<E>()) == value;
        }

        template <typename E>
        bool AllKnown(const nlohmann::json &j, std::initializer_list<const char *> fields)
        {
            return std::ranges::all_of(fields, [&j](const char *field) { return IsKnownName<E>(j[field]); });
        }

        // Optional fields are read with json::value, which throws nlohmann::json::type_error for a present
        // field of the wrong type (e.g. "deadzone": "0.2"). Checked first, so a bad one is a parse error.
        bool IsValidGamepadId(const nlohmann::json &j)
        {
            if (!j.contains("gamepadId"))
            {
                return true;
            }
            // Read as an int: a larger id would wrap
            constexpr auto MaxId = static_cast<std::int64_t>(std::numeric_limits<int>::max());
            const auto &id = j["gamepadId"];
            if (id.is_string())
            {
                return id == "any"; // the gamepad used last
            }
            if (id.is_number_unsigned())
            {
                return id.get<std::uint64_t>() <= static_cast<std::uint64_t>(MaxId);
            }
            return id.is_number_integer() && id.get<std::int64_t>() >= 0 && id.get<std::int64_t>() <= MaxId;
        }

        /// A gamepadId that IsValidGamepadId accepted
        int GamepadIdOf(const nlohmann::json &j)
        {
            if (!j.contains("gamepadId"))
            {
                return 0;
            }
            return j["gamepadId"].is_string() ? AnyGamepad : j["gamepadId"].get<int>();
        }

        bool IsOptionalNumber(const nlohmann::json &j, const char *field)
        {
            return !j.contains(field) || j[field].is_number();
        }

        bool IsOptionalBool(const nlohmann::json &j, const char *field)
        {
            return !j.contains(field) || j[field].is_boolean();
        }

        bool IsValidPressPoint(const nlohmann::json &j)
        {
            if (!j.contains("pressPoint"))
            {
                return true;
            }
            if (!j["pressPoint"].is_number())
            {
                return false;
            }
            const double value = j["pressPoint"].get<double>();
            return value >= 0.0 && value <= 1.0;
        }

    // chordDepth counts the Chords this binding sits inside, so nesting is bounded
    std::expected<std::unique_ptr<InputBinding>, BindingParseError> CreateBinding(
        InputDevice *window,
        const nlohmann::json &j,
        const int chordDepth
    )
    {
        if (!j.contains("type") || !j["type"].is_string())
        {
            return std::unexpected(BindingParseError::MissingType);
        }

        if (!IsKnownName<BindingType>(j["type"]))
        {
            return std::unexpected(BindingParseError::InvalidType);
        }
        const BindingType type = j["type"].get<BindingType>();

        switch (type)
        {
        case BindingType::KeyboardButton:
            {
                if (!j.contains("key"))
                    return std::unexpected(BindingParseError::MissingKey);
                if (!AllKnown<Key>(j, {"key"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                return std::make_unique<KeyboardButtonBinding>(
                    window,
                    j["key"].get<Key>()
                );
            }

        case BindingType::GamepadAxis:
            {
                if (!j.contains("axis"))
                    return std::unexpected(BindingParseError::MissingAxis);
                if (!AllKnown<GamepadAxis>(j, {"axis"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                if (!IsValidGamepadId(j) || !IsValidPressPoint(j) ||
                    (j.contains("direction") && !IsKnownName<AxisDirection>(j["direction"])))
                    return std::unexpected(BindingParseError::InvalidOptionalField);
                return std::make_unique<AxisBinding>(
                    window,
                    j["axis"].get<GamepadAxis>(),
                    GamepadIdOf(j),
                    j.contains("direction") ? j["direction"].get<AxisDirection>() : AxisDirection::Both,
                    j.value("pressPoint", 0.0f)
                );
            }

        case BindingType::GamepadButtonComposite:
            {
                if (!j.contains("up") || !j.contains("down") ||
                    !j.contains("left") || !j.contains("right"))
                    return std::unexpected(BindingParseError::MissingCompositeKeys);
                if (!AllKnown<GamepadButton>(j, {"up", "down", "left", "right"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                if (!IsValidGamepadId(j))
                    return std::unexpected(BindingParseError::InvalidOptionalField);
                return std::make_unique<GamepadButtonCompositeBinding>(
                    window,
                    j["up"].get<GamepadButton>(),
                    j["down"].get<GamepadButton>(),
                    j["left"].get<GamepadButton>(),
                    j["right"].get<GamepadButton>(),
                    GamepadIdOf(j)
                );
            }

        case BindingType::Chord:
            {
                if (!j.contains("modifier") || !j["modifier"].is_object() ||
                    !j.contains("binding") || !j["binding"].is_object())
                    return std::unexpected(BindingParseError::MissingChordBinding);
                if (chordDepth >= MaxChordDepth)
                    return std::unexpected(BindingParseError::ChordTooDeep);
                auto modifier = CreateBinding(window, j["modifier"], chordDepth + 1);
                if (!modifier)
                    return std::unexpected(modifier.error());
                auto binding = CreateBinding(window, j["binding"], chordDepth + 1);
                if (!binding)
                    return std::unexpected(binding.error());
                return std::make_unique<ChordBinding>(window, std::move(*modifier), std::move(*binding));
            }

        case BindingType::GamepadStick:
            {
                if (!j.contains("xAxis") || !j.contains("yAxis"))
                    return std::unexpected(BindingParseError::MissingAxis);
                if (!AllKnown<GamepadAxis>(j, {"xAxis", "yAxis"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                if (!IsValidGamepadId(j) || !IsOptionalNumber(j, "deadzone") ||
                    !IsOptionalBool(j, "invertX") || !IsOptionalBool(j, "invertY"))
                    return std::unexpected(BindingParseError::InvalidOptionalField);
                return std::make_unique<GamepadStickBinding>(
                    window,
                    j["xAxis"].get<GamepadAxis>(),
                    j["yAxis"].get<GamepadAxis>(),
                    GamepadIdOf(j),
                    j.value("deadzone", 0.15f),
                    j.value("invertX", false),
                    j.value("invertY", false)
                );
            }

        case BindingType::Vector2Composite:
            {
                if (!j.contains("up") || !j.contains("down") ||
                    !j.contains("left") || !j.contains("right"))
                    return std::unexpected(BindingParseError::MissingCompositeKeys);
                if (!AllKnown<Key>(j, {"up", "down", "left", "right"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                return std::make_unique<Vector2CompositeBinding>(
                    window,
                    j["up"].get<Key>(),
                    j["down"].get<Key>(),
                    j["left"].get<Key>(),
                    j["right"].get<Key>()
                );
            }

        case BindingType::MouseButton:
            {
                if (!j.contains("button"))
                    return std::unexpected(BindingParseError::MissingButton);
                if (!AllKnown<MouseButton>(j, {"button"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                return std::make_unique<MouseButtonBinding>(
                    window,
                    j["button"].get<MouseButton>()
                );
            }

        case BindingType::GamepadButton:
            {
                if (!j.contains("button"))
                    return std::unexpected(BindingParseError::MissingButton);
                if (!AllKnown<GamepadButton>(j, {"button"}))
                    return std::unexpected(BindingParseError::InvalidValue);
                if (!IsValidGamepadId(j))
                    return std::unexpected(BindingParseError::InvalidOptionalField);
                return std::make_unique<GamepadButtonBinding>(
                    window,
                    j["button"].get<GamepadButton>(),
                    GamepadIdOf(j)
                );
            }
        }

        return std::unexpected(BindingParseError::InvalidType);
    }
    }

    std::expected<std::unique_ptr<InputBinding>, BindingParseError> CreateBindingFromJson(
        InputDevice *window,
        const nlohmann::json &j
    )
    {
        return CreateBinding(window, j, 0);
    }
}

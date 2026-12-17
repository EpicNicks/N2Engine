#include "WebInputMap.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <utility>

namespace N2Engine::Web
{
    using Input::Key;
    using Input::MouseButton;

    namespace
    {
        const std::unordered_map<std::string, Key> &DomCodes()
        {
            static const std::unordered_map<std::string, Key> codes = [] {
                std::unordered_map<std::string, Key> map = {
                    {"Space", Key::Space},
                    {"Quote", Key::Apostrophe},
                    {"Comma", Key::Comma},
                    {"Minus", Key::Minus},
                    {"Period", Key::Period},
                    {"Slash", Key::Slash},
                    {"Semicolon", Key::Semicolon},
                    {"Equal", Key::Equal},
                    {"BracketLeft", Key::LeftBracket},
                    {"Backslash", Key::Backslash},
                    {"BracketRight", Key::RightBracket},
                    {"Backquote", Key::GraveAccent},
                    {"Escape", Key::Escape},
                    {"Enter", Key::Enter},
                    {"Tab", Key::Tab},
                    {"Backspace", Key::Backspace},
                    {"Insert", Key::Insert},
                    {"Delete", Key::Delete},
                    {"ArrowRight", Key::Right},
                    {"ArrowLeft", Key::Left},
                    {"ArrowDown", Key::Down},
                    {"ArrowUp", Key::Up},
                    {"PageUp", Key::PageUp},
                    {"PageDown", Key::PageDown},
                    {"Home", Key::Home},
                    {"End", Key::End},
                    {"CapsLock", Key::CapsLock},
                    {"ScrollLock", Key::ScrollLock},
                    {"NumLock", Key::NumLock},
                    {"PrintScreen", Key::PrintScreen},
                    {"Pause", Key::Pause},
                    {"NumpadDecimal", Key::KpDecimal},
                    {"NumpadDivide", Key::KpDivide},
                    {"NumpadMultiply", Key::KpMultiply},
                    {"NumpadSubtract", Key::KpSubtract},
                    {"NumpadAdd", Key::KpAdd},
                    {"NumpadEnter", Key::KpEnter},
                    {"NumpadEqual", Key::KpEqual},
                    {"ShiftLeft", Key::LeftShift},
                    {"ControlLeft", Key::LeftControl},
                    {"AltLeft", Key::LeftAlt},
                    {"MetaLeft", Key::LeftSuper},
                    {"ShiftRight", Key::RightShift},
                    {"ControlRight", Key::RightControl},
                    {"AltRight", Key::RightAlt},
                    {"MetaRight", Key::RightSuper},
                    {"ContextMenu", Key::Menu},
                };
                // The runs below are consecutive in the Key enum (InputTypes.hpp), in the order of their names
                for (int i = 0; i < 26; ++i)
                {
                    map.emplace(std::string("Key") + static_cast<char>('A' + i),
                                static_cast<Key>(static_cast<int>(Key::A) + i));
                }
                for (int i = 0; i < 10; ++i)
                {
                    map.emplace(std::string("Digit") + static_cast<char>('0' + i),
                                static_cast<Key>(static_cast<int>(Key::Key0) + i));
                    map.emplace(std::string("Numpad") + static_cast<char>('0' + i),
                                static_cast<Key>(static_cast<int>(Key::Kp0) + i));
                }
                for (int i = 0; i < 12; ++i)
                {
                    map.emplace("F" + std::to_string(i + 1), static_cast<Key>(static_cast<int>(Key::F1) + i));
                }
                return map;
            }();
            return codes;
        }
    }

    Key KeyFromDomCode(const std::string_view code)
    {
        const auto &codes = DomCodes();
        const auto it = codes.find(std::string(code));
        return it == codes.end() ? Key::Unknown : it->second;
    }

    std::optional<MouseButton> MouseButtonFromDom(const int domButton)
    {
        switch (domButton)
        {
        case 0: return MouseButton::Left;
        case 1: return MouseButton::Middle;
        case 2: return MouseButton::Right;
        case 3: return MouseButton::Button4;
        case 4: return MouseButton::Button5;
        default: return std::nullopt;
        }
    }

    std::string_view TypedTextFromKey(const std::string_view key, const bool ctrlOrMeta)
    {
        if (ctrlOrMeta || key.empty())
        {
            return {};
        }
        // One code point: the first byte says how long its UTF-8 sequence is
        const auto lead = static_cast<unsigned char>(key[0]);
        const std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 0;
        if (length == 0 || key.size() != length || (length == 1 && (lead < 0x20 || lead == 0x7F)))
        {
            return {};
        }
        return key;
    }

    bool SuppressesBrowserDefault(const Key key)
    {
        switch (key)
        {
        case Key::Space:
        case Key::Up:
        case Key::Down:
        case Key::Left:
        case Key::Right:
        case Key::PageUp:
        case Key::PageDown:
        case Key::Home:
        case Key::End:
        case Key::Tab:
        case Key::Backspace:
            return true;
        default:
            return false;
        }
    }

    float ClientToRender(const double client, const double origin, const double cssExtent, const int renderExtent)
    {
        if (cssExtent <= 0.0)
        {
            return 0.0f;
        }
        return static_cast<float>((client - origin) / cssExtent * static_cast<double>(renderExtent));
    }

    float WheelToScroll(const double delta, const int domDeltaMode, const bool invert)
    {
        // A notch of a mouse wheel is 100 pixels in Chrome and Edge and 3 lines in Firefox; a page is taken as one notch
        double notches = delta;
        if (domDeltaMode == 0)
        {
            notches = delta / 100.0;
        }
        else if (domDeltaMode == 1)
        {
            notches = delta / 3.0;
        }
        return static_cast<float>(invert ? -notches : notches);
    }

    namespace
    {
        /// Real screens report at most about 4; anything above is clamped
        constexpr double MaxDevicePixelRatio = 16.0;
    }

    RenderSize FitRenderSize(const double cssWidth, const double cssHeight, const double devicePixelRatio, const int maxWidth)
    {
        if (!(cssWidth >= 1.0) || !(cssHeight >= 1.0))
        {
            return {};
        }
        const double ratio = std::isfinite(devicePixelRatio) && devicePixelRatio > 0.0 ? std::min(devicePixelRatio, MaxDevicePixelRatio) : 1.0;
        const double deviceWidth = cssWidth * ratio;
        const double deviceHeight = cssHeight * ratio;
        // Capped by width, and by area at 16:10 of that width, so a tall canvas (a phone held upright) costs no more than
        // a wide one
        const double maxArea = static_cast<double>(maxWidth) * maxWidth * 0.625;
        const double scale = std::min({1.0, maxWidth / deviceWidth, std::sqrt(maxArea / (deviceWidth * deviceHeight))});
        return {std::max(1, static_cast<int>(std::lround(deviceWidth * scale))),
                std::max(1, static_cast<int>(std::lround(deviceHeight * scale)))};
    }

    float RenderDpi(const int renderWidth, const double cssWidth)
    {
        constexpr double CssPixelsPerInch = 96.0;
        if (renderWidth <= 0 || !std::isfinite(cssWidth) || cssWidth <= 0.0)
        {
            return 0.0f;
        }
        return static_cast<float>(CssPixelsPerInch * renderWidth / cssWidth);
    }

    bool IsStandardGamepadMapping(const std::string_view mapping)
    {
        return mapping == "standard";
    }

    Input::GamepadState GamepadStateFromStandard(const std::span<const double> axes,
                                                 const std::span<const DomGamepadButton> buttons)
    {
        using Input::GamepadAxis;
        using Input::GamepadButton;
        // The standard layout's button order (https://w3c.github.io/gamepad/#remapping); 6 and 7 are the triggers
        constexpr int Triggers[2] = {6, 7};
        constexpr std::pair<int, GamepadButton> Buttons[] = {
            {0, GamepadButton::South},      {1, GamepadButton::East},       {2, GamepadButton::West},
            {3, GamepadButton::North},      {4, GamepadButton::LeftBumper}, {5, GamepadButton::RightBumper},
            {8, GamepadButton::Back},       {9, GamepadButton::Start},      {10, GamepadButton::LeftThumb},
            {11, GamepadButton::RightThumb}, {12, GamepadButton::DpadUp},   {13, GamepadButton::DpadDown},
            {14, GamepadButton::DpadLeft},  {15, GamepadButton::DpadRight}, {16, GamepadButton::Guide},
        };
        constexpr std::pair<int, GamepadAxis> Sticks[] = {
            {0, GamepadAxis::LeftX}, {1, GamepadAxis::LeftY}, {2, GamepadAxis::RightX}, {3, GamepadAxis::RightY}};

        const auto finite = [](const double v) { return std::isfinite(v) ? v : 0.0; };
        Input::GamepadState state;
        for (const auto &[index, button] : Buttons)
        {
            if (index < static_cast<int>(buttons.size()))
            {
                state.buttons[static_cast<std::size_t>(button)] = buttons[static_cast<std::size_t>(index)].pressed;
            }
        }
        for (const auto &[index, axis] : Sticks)
        {
            const double v = index < static_cast<int>(axes.size()) ? finite(axes[static_cast<std::size_t>(index)]) : 0.0;
            state.axes[static_cast<std::size_t>(axis)] = static_cast<float>(std::clamp(v, -1.0, 1.0));
        }
        const GamepadAxis triggerAxes[2] = {GamepadAxis::LeftTrigger, GamepadAxis::RightTrigger};
        for (int t = 0; t < 2; ++t)
        {
            const int index = Triggers[t];
            const double pulled = index < static_cast<int>(buttons.size())
                                      ? std::clamp(finite(buttons[static_cast<std::size_t>(index)].value), 0.0, 1.0)
                                      : 0.0;
            state.axes[static_cast<std::size_t>(triggerAxes[t])] = static_cast<float>(pulled * 2.0 - 1.0);
        }
        return state;
    }
}

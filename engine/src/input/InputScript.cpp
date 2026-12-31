#include "engine/input/InputScript.hpp"

#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>

#include <nlohmann/json.hpp>

#include "engine/input/Mouse.hpp"
#include "engine/serialization/JsonLimits.hpp"

namespace N2Engine::Input
{
    namespace
    {
        /// A name from outside, for a message: no control characters, and at most 100 bytes
        std::string Shown(std::string_view text)
        {
            constexpr std::size_t maxBytes = 100;
            const bool cut = text.size() > maxBytes;
            if (cut)
            {
                std::size_t end = maxBytes;
                while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
                {
                    --end; // not in the middle of a character
                }
                text = text.substr(0, end);
            }
            std::string shown;
            for (const char c : text)
            {
                const auto byte = static_cast<unsigned char>(c);
                shown += byte < 0x20 || byte == 0x7F ? '?' : c;
            }
            return cut ? shown + "..." : shown;
        }

        /// A number member of an event: present, a JSON number, and finite
        std::optional<float> FiniteNumber(const nlohmann::json &event, const char *member)
        {
            const auto found = event.find(member);
            if (found == event.end() || !found->is_number())
            {
                return std::nullopt;
            }
            const double value = found->get<double>();
            if (!std::isfinite(value) || std::abs(value) > 1.0e9)
            {
                return std::nullopt;
            }
            return static_cast<float>(value);
        }
    }

    std::expected<std::vector<InputEvent>, std::string> ParseInputEvents(const nlohmann::json &events,
                                                                         const std::size_t maxEvents)
    {
        if (!events.is_array())
        {
            return std::unexpected("events must be a JSON array of InputEvent objects");
        }
        if (events.size() > maxEvents)
        {
            return std::unexpected(std::format("At most {} input events at once, not {}", maxEvents, events.size()));
        }

        std::vector<InputEvent> parsed;
        parsed.reserve(events.size());
        for (std::size_t i = 0; i < events.size(); ++i)
        {
            const nlohmann::json &event = events[i];
            const auto bad = [i](const std::string &why)
            {
                return std::unexpected(std::format("events[{}]: {}", i, why));
            };
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
            {
                return bad("not an object with a string \"type\"");
            }
            const std::string type = event.at("type").get<std::string>();
            InputEvent action;
            if (type == "key" || type == "mouseButton")
            {
                const bool isKey = type == "key";
                const char *nameMember = isKey ? "key" : "button";
                if (!event.contains(nameMember) || !event.at(nameMember).is_string())
                {
                    return bad(std::format("{} needs a string \"{}\"", type, nameMember));
                }
                if (!event.contains("down") || !event.at("down").is_boolean())
                {
                    return bad(type + " needs a boolean \"down\"");
                }
                const std::string name = event.at(nameMember).get<std::string>();
                action.down = event.at("down").get<bool>();
                if (isKey)
                {
                    action.kind = InputEvent::Kind::Key;
                    action.key = event.at(nameMember).get<Key>();
                    // An unknown name reads as the enum's first entry: only a name that comes back is a key
                    if (action.key == Key::Unknown || nlohmann::json(action.key).get<std::string>() != name)
                    {
                        return bad("unknown key \"" + Shown(name) + "\"");
                    }
                }
                else
                {
                    action.kind = InputEvent::Kind::MouseButton;
                    action.button = event.at(nameMember).get<MouseButton>();
                    if (nlohmann::json(action.button).get<std::string>() != name)
                    {
                        return bad("unknown mouse button \"" + Shown(name) + "\"");
                    }
                }
            }
            else if (type == "pointer" || type == "scroll")
            {
                const std::optional<float> x = FiniteNumber(event, "x");
                const std::optional<float> y = FiniteNumber(event, "y");
                if (!x || !y)
                {
                    return bad(type + " needs finite numbers \"x\" and \"y\"");
                }
                action.kind = type == "pointer" ? InputEvent::Kind::Pointer : InputEvent::Kind::Scroll;
                action.x = *x;
                action.y = *y;
            }
            else if (type == "releaseAll")
            {
                action.kind = InputEvent::Kind::ReleaseAll;
            }
            else
            {
                return bad("unknown type \"" + Shown(type) + "\"");
            }
            parsed.push_back(action);
        }
        return parsed;
    }

    void InjectedInput::Apply(const std::span<const InputEvent> events)
    {
        for (const InputEvent &event : events)
        {
            switch (event.kind)
            {
            case InputEvent::Kind::Key:
                _keys.SetKey(event.key, event.down);
                break;
            case InputEvent::Kind::MouseButton:
                _keys.SetMouseButton(event.button, event.down);
                break;
            case InputEvent::Kind::Pointer:
                _pointer = Math::Vector2(event.x, event.y);
                break;
            case InputEvent::Kind::Scroll:
                if (Mouse *mouse = Mouse::Get())
                {
                    mouse->AccumulateScroll(event.x, event.y);
                }
                break;
            case InputEvent::Kind::ReleaseAll:
                _keys.ReleaseAll();
                break;
            }
        }
    }

    void InjectedInput::BeforeFrame() const
    {
        Mouse *mouse = Mouse::Get();
        if (mouse == nullptr)
        {
            return;
        }
        std::uint32_t buttons = 0;
        for (int button = 0; button < Mouse::ButtonCount; ++button)
        {
            if (_keys.IsMouseButtonDown(static_cast<MouseButton>(button)))
            {
                buttons |= Mouse::ButtonBit(button);
            }
        }
        mouse->InjectPointer(_pointer ? *_pointer : mouse->GetPosition(), buttons);
    }

    std::expected<InputScript, std::string> InputScript::Parse(const std::string_view text)
    {
        const nlohmann::json root = JsonLimits::NestsDeeperThan(text, 16)
                                        ? nlohmann::json(nlohmann::json::value_t::discarded)
                                        : nlohmann::json::parse(text, nullptr, false, true); // comments allowed
        if (root.is_discarded())
        {
            return std::unexpected("not valid JSON");
        }
        const nlohmann::json *ops = &root;
        if (root.is_object() && root.contains("ops"))
        {
            ops = &root.at("ops");
        }
        if (!ops->is_array())
        {
            return std::unexpected("needs an array of operations, or an object with one as \"ops\"");
        }

        InputScript script;
        for (std::size_t i = 0; i < ops->size(); ++i)
        {
            const nlohmann::json &op = (*ops)[i];
            const auto bad = [i](const std::string_view why)
            {
                return std::unexpected(std::format("ops[{}]: {}", i, why));
            };
            if (!op.is_object() || op.size() != 1)
            {
                return bad("not an object with one operation, input or step");
            }
            const std::string &name = op.begin().key();
            const nlohmann::json &value = op.begin().value();
            if (name == "input")
            {
                if (!value.is_object() || !value.contains("events"))
                {
                    return bad("input needs \"events\"");
                }
                auto events = ParseInputEvents(value.at("events"), MaxEventsPerInput);
                if (!events)
                {
                    return bad(events.error());
                }
                script._entries.push_back({script._frames, std::move(*events)});
            }
            else if (name == "step")
            {
                constexpr std::uint64_t most = 1'000'000;
                if (!value.is_object() || !value.contains("frames") || !value.at("frames").is_number_unsigned() ||
                    value.at("frames").get<std::uint64_t>() < 1 || value.at("frames").get<std::uint64_t>() > most)
                {
                    return bad(std::format("step needs \"frames\", a whole number from 1 to {}", most));
                }
                script._frames += value.at("frames").get<std::uint64_t>();
            }
            else if (name == "screenshot" || name == "expectLog")
            {
                ++script._leftOut;
            }
            else
            {
                return bad("unknown operation \"" + Shown(name) + "\": input and step are the ones a run takes");
            }
        }
        return script;
    }

    std::expected<InputScript, std::string> InputScript::Load(const std::filesystem::path &file)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(file, error);
        if (error)
        {
            return std::unexpected("could not be read: " + error.message());
        }
        if (size > MaxFileBytes)
        {
            return std::unexpected(std::format("is larger than {} MB", MaxFileBytes / 1024 / 1024));
        }
        std::ifstream stream(file, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(stream), {}};
        if (!stream)
        {
            return std::unexpected("could not be read");
        }
        return Parse(text);
    }

    void InputScript::BeforeFrame(InjectedInput &input)
    {
        for (; _next < _entries.size() && _entries[_next].frame <= _frame; ++_next)
        {
            input.Apply(_entries[_next].events);
        }
        ++_frame;
        input.BeforeFrame();
    }
}

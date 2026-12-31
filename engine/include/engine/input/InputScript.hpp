#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <math/Vector2.hpp>
#include <nlohmann/json_fwd.hpp>

#include "engine/input/InputTypes.hpp"
#include "engine/input/KeySource.hpp"

namespace N2Engine::Input
{
    /// One event of input that a program gives a game in place of a person: the editor protocol's InputEvent
    struct InputEvent
    {
        enum class Kind : std::uint8_t
        {
            Key,
            MouseButton,
            Pointer,
            Scroll,
            ReleaseAll
        };
        Kind kind = Kind::ReleaseAll;
        Key key = Key::Unknown;
        MouseButton button = MouseButton::Left;
        bool down = false;
        float x = 0.0f;
        float y = 0.0f;
    };

    /// Reads a JSON array of events, at most maxEvents. All of them are checked: an error names the first bad one.
    std::expected<std::vector<InputEvent>, std::string> ParseInputEvents(const nlohmann::json &events, std::size_t maxEvents);

    /**
     * The keys, the mouse buttons and the pointer of a game that gets its input from a program (the editor's play host, the
     * player's --input). Install Keys() with KeySource::Set; call BeforeFrame before each frame.
     */
    class InjectedInput
    {
    public:
        void Apply(std::span<const InputEvent> events);
        /// Every key and button up
        void ReleaseAll() { _keys.ReleaseAll(); }
        /// Puts the pointer and its buttons back: a window's own device is sampled over them otherwise. Until the first
        /// pointer event the pointer is left where the device (or the last injection) put it.
        void BeforeFrame() const;

        [[nodiscard]] const InjectedKeys &Keys() const { return _keys; }

    private:
        InjectedKeys _keys;
        std::optional<Math::Vector2> _pointer;
    };

    /**
     * Input for a whole run, from a file: the operations of the MCP tool n2_play_script (docs/profiler.html#input), a JSON
     * array of {"input": {"events": [...]}} and {"step": {"frames": N}}, or an object with that array as "ops". Input takes
     * effect at the next frame; a step lets N frames go by. "screenshot" and "expectLog" are left out, and counted.
     */
    class InputScript
    {
    public:
        static constexpr std::size_t MaxFileBytes = 16 * 1024 * 1024;
        static constexpr std::size_t MaxEventsPerInput = 1024;

        static std::expected<InputScript, std::string> Parse(std::string_view text);
        static std::expected<InputScript, std::string> Load(const std::filesystem::path &file);

        /// Gives `input` what is due at the next frame, the first call's being frame 0. What the last operation left held
        /// down stays down.
        void BeforeFrame(InjectedInput &input);

        /// The frames the script lasts
        [[nodiscard]] std::uint64_t Frames() const { return _frames; }
        /// Operations that only n2_play_script knows (screenshot, expectLog)
        [[nodiscard]] std::size_t LeftOut() const { return _leftOut; }

    private:
        struct Entry
        {
            std::uint64_t frame = 0;
            std::vector<InputEvent> events;
        };
        std::vector<Entry> _entries; ///< in the order of their frames
        std::size_t _next = 0;
        std::uint64_t _frame = 0;
        std::uint64_t _frames = 0;
        std::size_t _leftOut = 0;
    };
}

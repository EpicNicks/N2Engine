#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include "text/Types.hpp"

// Arabic and right-to-left text (docs/text.html#arabic): which letters join and how (HarfBuzz, ShapingFont.cpp) and in which order
// a line shows its characters (SheenBidi, Bidi.cpp). The textshaping module: without it nothing here finds anything to do.
namespace N2Engine::Text::Detail
{
    /// A letter, mark, digit or sign of the Arabic script, whose glyph depends on its neighbours
    [[nodiscard]] constexpr bool IsJoined(const char32_t c)
    {
        return (c >= 0x0600 && c <= 0x06FF) || (c >= 0x0750 && c <= 0x077F) || (c >= 0x0870 && c <= 0x08FF) ||
               (c >= 0xFB50 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFC);
    }

    /// The zero-width non-joiner and joiner: Persian writes the first inside words
    [[nodiscard]] constexpr bool IsJoinControl(const char32_t c) { return c == 0x200C || c == 0x200D; }

    /// Characters that only say in which direction their neighbours run; they are never drawn
    [[nodiscard]] constexpr bool IsDirectionControl(const char32_t c)
    {
        return c == 0x061C || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
    }

    /// Whether the text may need anything but one glyph after another from left to right (never without the module)
    [[nodiscard]] bool IsComplex(std::u32string_view text);

    /// Whether the text runs from the right: its first letter does (rules P2 and P3 of UAX #9)
    [[nodiscard]] bool IsRightToLeft(std::u32string_view text);

    /// The level of each character of a paragraph (UAX #9): odd ones run from the right
    [[nodiscard]] std::vector<std::uint8_t> DirectionLevels(std::u32string_view paragraph, bool rightToLeft);

    /// The character drawn for c where text runs from the right: ")" for "("
    [[nodiscard]] char32_t Mirrored(char32_t c);

    struct JoinedGlyph
    {
        GlyphId glyph = 0; // 0: the font has none
        std::size_t index = 0; // of the first character it stands for
        int advance = 0; // these in font units
        int xOffset = 0;
        int yOffset = 0;
        bool first = true; // the first glyph of its character (a mark on a letter is not)
    };

    /// The rules in a font for joining letters and placing marks. Immutable, so many threads can use it.
    class ShapingFont
    {
    public:
        /// font must outlive it
        explicit ShapingFont(std::span<const std::byte> font);
        ~ShapingFont();
        ShapingFont(const ShapingFont &) = delete;
        ShapingFont &operator=(const ShapingFont &) = delete;

        /// The glyphs of text[begin, end), in the order of the text; those around it are looked at for joining
        [[nodiscard]] std::vector<JoinedGlyph> Shape(std::u32string_view text, std::size_t begin, std::size_t end,
                                                     bool rightToLeft) const;

        /// Adds every glyph that text made of these characters can need
        void AddForms(std::span<const char32_t> characters, std::set<GlyphId> &glyphs) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}

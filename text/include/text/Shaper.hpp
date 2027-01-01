#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "text/Types.hpp"

namespace N2Engine::Text
{
    class SdfFont;

    /// One positioned glyph from a shaper. Distances are in ems.
    struct ShapedGlyph
    {
        GlyphId glyph = 0;
        /// The (first) codepoint of the cluster, which layout uses to find spaces, tabs and hyphens
        char32_t codepoint = 0;
        /// Byte offset of the cluster in the UTF-8 text
        std::uint32_t cluster = 0;
        /// Pen advance after this glyph, without kerning
        float xAdvance = 0.0f;
        /// Pair kerning with the next glyph. Kept apart from xAdvance because layout applies it only when
        /// the next glyph is on the same line: a line's last glyph isn't kerned against the next line.
        float kern = 0.0f;
        float xOffset = 0.0f;
        float yOffset = 0.0f;
        /// The font (or its atlas) has no glyph for the codepoint; glyph is the fallback
        bool missing = false;
        /// The direction level of UAX #9: layout shows a stretch of odd ones from the right. Shapers give the glyphs in the
        /// order of the text, whatever the direction.
        std::uint8_t level = 0;
        /// Joined to its neighbours (Arabic): letter spacing would tear the word
        bool joined = false;
        /// Not the first glyph of its cluster (a mark on a letter): a line never begins with it
        bool continuation = false;
    };

    /// Whether this build has the textshaping module (Arabic letters join, and right-to-left text runs from the right)
    [[nodiscard]] bool IsShapingInBuild();

    /// Turns a run of codepoints (one paragraph, no line breaks) into glyphs. Layout only consumes
    /// ShapedGlyphs. Every glyph a shaper returns should be in the font's atlas; anything else draws as
    /// the fallback glyph.
    class IShaper
    {
    public:
        virtual ~IShaper() = default;

        /// Appends the shaped run to out. clusters[i] is the byte offset of codepoints[i].
        virtual void Shape(const SdfFont &font, std::u32string_view codepoints,
                           std::span<const std::uint32_t> clusters, std::vector<ShapedGlyph> &out) const = 0;
    };

    /// No shaping: one glyph per codepoint, from the atlas's cmap, plus pair kerning. Codepoints the
    /// atlas lacks become the fallback glyph (marked missing). A tab shapes as a space; layout moves it
    /// to the next tab stop.
    class BasicShaper final : public IShaper
    {
    public:
        void Shape(const SdfFont &font, std::u32string_view codepoints, std::span<const std::uint32_t> clusters,
                   std::vector<ShapedGlyph> &out) const override;
    };

    /// What layout uses when LayoutOptions::shaper is null. Arabic goes through the font's own rules (joined letters, ligatures,
    /// marks), and every character gets its direction level; the rest of the text, and a text without any right-to-left
    /// character, is BasicShaper's.
    class TextShaper final : public IShaper
    {
    public:
        void Shape(const SdfFont &font, std::u32string_view codepoints, std::span<const std::uint32_t> clusters,
                   std::vector<ShapedGlyph> &out) const override;
    };

    [[nodiscard]] const IShaper &GetBasicShaper();
    [[nodiscard]] const IShaper &GetTextShaper();
}

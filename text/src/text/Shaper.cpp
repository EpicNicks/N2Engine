#include "text/Shaper.hpp"

#include <string>

#include "ComplexText.hpp"
#include "text/SdfFont.hpp"

namespace N2Engine::Text
{
    void BasicShaper::Shape(const SdfFont &font, const std::u32string_view codepoints,
                            const std::span<const std::uint32_t> clusters, std::vector<ShapedGlyph> &out) const
    {
        const FontAtlas &atlas = font.GetAtlas();
        const IFontFace &face = font.GetFace();
        const float unitsPerEm = static_cast<float>(font.GetMetrics().unitsPerEm);
        const AtlasGlyph *fallback = atlas.GetFallbackGlyph();

        const std::size_t first = out.size();
        for (std::size_t i = 0; i < codepoints.size(); ++i)
        {
            const char32_t codepoint = codepoints[i];
            const AtlasGlyph *entry = atlas.FindCodepoint(codepoint == U'\t' ? U' ' : codepoint);

            ShapedGlyph shaped;
            shaped.codepoint = codepoint;
            shaped.cluster = i < clusters.size() ? clusters[i] : 0;
            if (entry != nullptr)
            {
                shaped.glyph = entry->glyph;
                shaped.xAdvance = entry->advance;
            }
            else if (codepoint != U'\t')
            {
                shaped.missing = true;
                if (fallback != nullptr)
                {
                    shaped.glyph = fallback->glyph;
                    shaped.xAdvance = fallback->advance;
                }
            }
            out.push_back(shaped);
        }

        // Pair kerning is recorded on the left glyph. Tabs (whose width layout decides) and fallback glyphs
        // aren't kerned.
        for (std::size_t i = first; i + 1 < out.size(); ++i)
        {
            const ShapedGlyph &left = out[i];
            const ShapedGlyph &right = out[i + 1];
            if (left.missing || right.missing || left.codepoint == U'\t' || right.codepoint == U'\t')
            {
                continue;
            }
            out[i].kern = static_cast<float>(face.GetKerning(left.glyph, right.glyph)) / unitsPerEm;
        }
    }

    namespace
    {
        /// Characters [begin, end) of the text, all Arabic and of one level
        void ShapeJoined(const SdfFont &font, const std::u32string_view text, const std::span<const std::uint32_t> clusters,
                         const std::size_t begin, const std::size_t end, const std::uint8_t level, std::vector<ShapedGlyph> &out)
        {
            const FontAtlas &atlas = font.GetAtlas();
            const AtlasGlyph *fallback = atlas.GetFallbackGlyph();
            const float unitsPerEm = static_cast<float>(font.GetMetrics().unitsPerEm);
            for (const Detail::JoinedGlyph &glyph : font.GetShapingFont().Shape(text, begin, end, level % 2 == 1))
            {
                ShapedGlyph shaped;
                shaped.codepoint = text[glyph.index];
                shaped.cluster = clusters[glyph.index];
                shaped.level = level;
                shaped.joined = true;
                shaped.continuation = !glyph.first;
                if (glyph.glyph != 0 && atlas.FindGlyph(glyph.glyph) != nullptr)
                {
                    shaped.glyph = glyph.glyph;
                    shaped.xAdvance = static_cast<float>(glyph.advance) / unitsPerEm;
                    shaped.xOffset = static_cast<float>(glyph.xOffset) / unitsPerEm;
                    shaped.yOffset = static_cast<float>(glyph.yOffset) / unitsPerEm;
                }
                else
                {
                    shaped.missing = true;
                    if (fallback != nullptr)
                    {
                        shaped.glyph = fallback->glyph;
                        shaped.xAdvance = fallback->advance;
                    }
                }
                out.push_back(shaped);
            }
        }

        /// Characters [begin, end), none of them Arabic and all of one level
        void ShapePlain(const SdfFont &font, const std::u32string_view text, const std::span<const std::uint32_t> clusters,
                        const std::size_t begin, const std::size_t end, const std::uint8_t level, std::vector<ShapedGlyph> &out)
        {
            const bool rightToLeft = level % 2 == 1;
            std::u32string drawn(text.substr(begin, end - begin));
            if (rightToLeft)
            {
                for (char32_t &c : drawn)
                {
                    c = Detail::Mirrored(c);
                }
            }
            const std::size_t first = out.size();
            GetBasicShaper().Shape(font, drawn, clusters.subspan(begin, end - begin), out);
            for (std::size_t i = first; i < out.size(); ++i)
            {
                out[i].codepoint = text[begin + (i - first)];
                out[i].level = level;
                if (rightToLeft)
                {
                    out[i].kern = 0.0f; // it is for the pair the other way round
                }
            }
        }
    }

    void TextShaper::Shape(const SdfFont &font, const std::u32string_view codepoints, const std::span<const std::uint32_t> clusters,
                           std::vector<ShapedGlyph> &out) const
    {
        if (!Detail::IsComplex(codepoints) || clusters.size() < codepoints.size())
        {
            GetBasicShaper().Shape(font, codepoints, clusters, out);
            return;
        }
        const std::vector<std::uint8_t> levels = Detail::DirectionLevels(codepoints, Detail::IsRightToLeft(codepoints));
        // A joiner belongs to the Arabic beside it
        const auto joined = [&codepoints](const std::size_t i)
        {
            const auto joins = [&codepoints](const std::size_t at) { return at < codepoints.size() && Detail::IsJoined(codepoints[at]); };
            return joins(i) || (Detail::IsJoinControl(codepoints[i]) && (joins(i + 1) || (i > 0 && joins(i - 1))));
        };
        for (std::size_t begin = 0; begin < codepoints.size();)
        {
            if (Detail::IsDirectionControl(codepoints[begin]))
            {
                ++begin; // it has done its work
                continue;
            }
            const bool arabic = joined(begin);
            std::size_t end = begin + 1;
            while (end < codepoints.size() && levels[end] == levels[begin] && joined(end) == arabic &&
                   !Detail::IsDirectionControl(codepoints[end]))
            {
                ++end;
            }
            if (arabic)
            {
                ShapeJoined(font, codepoints, clusters, begin, end, levels[begin], out);
            }
            else
            {
                ShapePlain(font, codepoints, clusters, begin, end, levels[begin], out);
            }
            begin = end;
        }
    }

    const IShaper &GetTextShaper()
    {
        static const TextShaper shaper{};
        return shaper;
    }

    const IShaper &GetBasicShaper()
    {
        static const BasicShaper shaper{};
        return shaper;
    }
}

#include "text/TextLayout.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <vector>

#include "LineBreak.hpp"
#include "text/SdfFont.hpp"
#include "text/Shaper.hpp"
#include "text/Utf8.hpp"

namespace N2Engine::Text
{
    namespace
    {
        // Spaces a line may break after, which don't count towards its width when trailing. No-break
        // space (U+00A0) is deliberately not one; the ideographic space (U+3000) is what Chinese and Japanese use.
        bool IsBreakingSpace(const char32_t c)
        {
            return c == U' ' || c == U'\t' || c == U'\u3000';
        }

        bool IsHyphen(const char32_t c)
        {
            return c == U'-' || c == U'\u2010';
        }

        bool IsIgnoredControl(const char32_t c)
        {
            return (c < 0x20 && c != U'\t') || (c >= 0x7F && c <= 0x9F);
        }

        // One paragraph's shaped glyphs (the text between line breaks) and its byte range
        struct Paragraph
        {
            std::vector<ShapedGlyph> glyphs;
            std::uint32_t byteBegin = 0;
            std::uint32_t byteEnd = 0;
        };

        class LineBuilder
        {
        public:
            LineBuilder(const SdfFont &font, const LayoutOptions &options, TextLayout &layout)
                : _atlas(font.GetAtlas()), _options(options), _layout(layout)
            {
                _letterSpacing = options.letterSpacing * options.fontSize;
                const AtlasGlyph *space = _atlas.FindCodepoint(U' ');
                const float spaceWidth = (space != nullptr ? space->advance : 0.5f) * options.fontSize;
                _tabStop = std::max(0.0f, options.tabWidth) * spaceWidth;
            }

            void AddParagraph(const Paragraph &paragraph)
            {
                const std::vector<ShapedGlyph> &glyphs = paragraph.glyphs;
                const std::size_t count = glyphs.size();
                const bool wrap = _options.maxWidth > 0.0f;
                const float limit = _options.maxWidth * (1.0f + 1e-5f) + 1e-6f; // float slack

                std::size_t start = 0;
                while (true)
                {
                    std::size_t end = count;
                    if (wrap)
                    {
                        float pen = 0.0f;
                        std::size_t lastBreak = start; // == start: no break opportunity yet
                        char32_t previous = 0; // the last character, accents on it left out
                        for (std::size_t i = start; i < count; ++i)
                        {
                            const ShapedGlyph &glyph = glyphs[i];
                            const bool space = IsBreakingSpace(glyph.codepoint);
                            const float size = _options.fontSize * ScaleOf(glyph.cluster);
                            // Chinese and Japanese break between characters. A space stays on the line it follows.
                            if (!space && i > start && Detail::CanBreakBetween(previous, glyph.codepoint))
                            {
                                lastBreak = i;
                            }
                            if (!Detail::IsCombining(glyph.codepoint))
                            {
                                previous = glyph.codepoint;
                            }
                            if (!space && i > start && pen + glyph.xAdvance * size + ExtraOf(glyph.cluster) > limit)
                            {
                                // Break at the last opportunity, or mid-word if the word fills the line
                                end = lastBreak > start ? lastBreak : i;
                                break;
                            }
                            // Kerned against the next glyph, which is on this line unless it breaks it
                            pen = Advance(glyph, pen) + glyph.kern * size;
                            if (space || IsHyphen(glyph.codepoint))
                            {
                                lastBreak = i + 1;
                            }
                        }
                    }

                    EmitLine(paragraph, start, end);
                    if (end >= count)
                    {
                        break;
                    }
                    start = end;
                }
            }

        private:
            float ScaleOf(const std::uint32_t cluster) const
            {
                if (cluster >= _options.metrics.size())
                {
                    return 1.0f;
                }
                const float scale = _options.metrics[cluster].scale;
                return std::isfinite(scale) && scale >= 0.0f ? scale : 1.0f;
            }

            /// The character's extra advance, in layout units
            float ExtraOf(const std::uint32_t cluster) const
            {
                if (cluster >= _options.metrics.size())
                {
                    return 0.0f;
                }
                const float extra = _options.metrics[cluster].extraAdvance;
                return std::isfinite(extra) ? extra * _options.fontSize * ScaleOf(cluster) : 0.0f;
            }

            float Advance(const ShapedGlyph &glyph, const float pen) const
            {
                if (glyph.codepoint == U'\t' && _tabStop > 0.0f)
                {
                    return (std::floor(pen / _tabStop + 1e-4f) + 1.0f) * _tabStop;
                }
                return pen + glyph.xAdvance * _options.fontSize * ScaleOf(glyph.cluster) +
                       _letterSpacing * ScaleOf(glyph.cluster) + ExtraOf(glyph.cluster);
            }

            // Adds glyphs [start, end) as a line, x from the line start and y from the baseline (LayoutText
            // aligns them once every line is known)
            void EmitLine(const Paragraph &paragraph, const std::size_t start, const std::size_t end)
            {
                const std::vector<ShapedGlyph> &glyphs = paragraph.glyphs;
                LineInfo line;
                line.firstQuad = _layout.quads.size();
                line.byteBegin = start < glyphs.size() ? glyphs[start].cluster : paragraph.byteBegin;
                line.byteEnd = end < glyphs.size() ? glyphs[end].cluster : paragraph.byteEnd;

                float pen = 0.0f;
                float visibleEnd = 0.0f;
                // An empty line is as high as the style where it stands
                float largest = start < end ? 0.0f : ScaleOf(line.byteBegin);
                for (std::size_t i = start; i < end; ++i)
                {
                    const ShapedGlyph &glyph = glyphs[i];
                    const float size = _options.fontSize * ScaleOf(glyph.cluster);
                    largest = std::max(largest, ScaleOf(glyph.cluster));
                    if (!IsBreakingSpace(glyph.codepoint))
                    {
                        const AtlasGlyph *entry = glyph.missing ? nullptr : _atlas.FindGlyph(glyph.glyph);
                        if (entry == nullptr)
                        {
                            entry = _atlas.GetFallbackGlyph();
                        }
                        if (entry != nullptr && entry->HasBitmap())
                        {
                            const float originX = pen + glyph.xOffset * size;
                            const float originY = glyph.yOffset * size;
                            GlyphQuad quad;
                            quad.position.minX = originX + entry->plane.minX * size;
                            quad.position.maxX = originX + entry->plane.maxX * size;
                            quad.position.minY = originY + entry->plane.minY * size;
                            quad.position.maxY = originY + entry->plane.maxY * size;
                            quad.uv = entry->uv;
                            quad.codepoint = glyph.codepoint;
                            quad.cluster = glyph.cluster;
                            _layout.quads.push_back(quad);
                        }
                        visibleEnd = pen + glyph.xAdvance * size + ExtraOf(glyph.cluster);
                    }
                    pen = Advance(glyph, pen);
                    if (i + 1 < end)
                    {
                        pen += glyph.kern * size; // never against the next line's first glyph
                    }
                }

                line.quadCount = _layout.quads.size() - line.firstQuad;
                line.width = std::max(0.0f, visibleEnd);
                line.scale = largest;
                _layout.lines.push_back(line);
            }

            const FontAtlas &_atlas;
            const LayoutOptions &_options;
            TextLayout &_layout;
            float _letterSpacing = 0.0f;
            float _tabStop = 0.0f;
        };
    }

    TextLayout LayoutText(const SdfFont &font, const std::string_view utf8, const LayoutOptions &options)
    {
        TextLayout layout;
        if (utf8.empty())
        {
            return layout;
        }

        // Negative (or NaN) sizes and spacings would flip or fold the layout; they're treated as 0
        const auto nonNegative = [](const float value) { return value > 0.0f ? value : 0.0f; };
        LayoutOptions sanitized = options;
        sanitized.fontSize = nonNegative(options.fontSize);
        sanitized.lineSpacing = nonNegative(options.lineSpacing);
        sanitized.tabWidth = nonNegative(options.tabWidth);
        sanitized.maxWidth = nonNegative(options.maxWidth);
        if (!std::isfinite(sanitized.letterSpacing))
        {
            sanitized.letterSpacing = 0.0f;
        }

        const IShaper &shaper = sanitized.shaper != nullptr ? *sanitized.shaper : GetBasicShaper();
        LineBuilder builder(font, sanitized, layout);
        std::unordered_set<char32_t> seenMissing;

        // Split into paragraphs at line breaks, shape each, and wrap it into lines
        std::u32string run;
        std::vector<std::uint32_t> clusters;
        Paragraph paragraph;
        const auto flush = [&](const std::uint32_t byteEnd)
        {
            paragraph.glyphs.clear();
            paragraph.byteEnd = byteEnd;
            shaper.Shape(font, run, clusters, paragraph.glyphs);
            for (const ShapedGlyph &glyph : paragraph.glyphs)
            {
                if (glyph.missing && seenMissing.insert(glyph.codepoint).second)
                {
                    layout.missingCodepoints.push_back(glyph.codepoint);
                }
            }
            builder.AddParagraph(paragraph);
            run.clear();
            clusters.clear();
        };

        std::size_t position = 0;
        while (position < utf8.size())
        {
            const auto byte = static_cast<std::uint32_t>(position);
            const char32_t c = DecodeUtf8Next(utf8, position);
            if (c == U'\n')
            {
                // A "\r" just before is dropped below as a control character, so "\r\n" is one break
                flush(byte);
                paragraph.byteBegin = static_cast<std::uint32_t>(position);
                continue;
            }
            if (IsIgnoredControl(c))
            {
                continue;
            }
            run.push_back(c);
            clusters.push_back(byte);
        }
        flush(static_cast<std::uint32_t>(utf8.size()));

        if (!layout.missingCodepoints.empty())
        {
            font.ReportMissingGlyph(layout.missingCodepoints.front());
        }

        // Vertical placement: font metrics scaled to layout units
        const FontMetrics &metrics = font.GetMetrics();
        const float scale = sanitized.fontSize / static_cast<float>(std::max(1, metrics.unitsPerEm));
        const float ascent = static_cast<float>(metrics.ascent) * scale;
        const float descent = static_cast<float>(metrics.descent) * scale;
        layout.lineHeight = static_cast<float>(metrics.ascent - metrics.descent + metrics.lineGap) * scale * sanitized.lineSpacing;

        // Each line's baseline, down from the block's top, and the block's height. Lines of one size are lineHeight
        // apart; with per-character metrics each pair is spaced by the descent above and the ascent below.
        std::vector<float> drop(layout.lines.size());
        float blockHeight = 0.0f;
        if (sanitized.metrics.empty())
        {
            for (std::size_t i = 0; i < drop.size(); ++i)
            {
                drop[i] = ascent + static_cast<float>(i) * layout.lineHeight;
            }
            blockHeight = (ascent - descent) + static_cast<float>(layout.lines.size() - 1) * layout.lineHeight;
        }
        else
        {
            const float gap = static_cast<float>(metrics.lineGap) * scale;
            float baseline = ascent * layout.lines.front().scale;
            for (std::size_t i = 0; i < drop.size(); ++i)
            {
                if (i > 0)
                {
                    baseline += (-descent * layout.lines[i - 1].scale + (ascent + gap) * layout.lines[i].scale) *
                                sanitized.lineSpacing;
                }
                drop[i] = baseline;
                blockHeight = std::max(blockHeight, baseline - descent * layout.lines[i].scale);
            }
        }
        float top = 0.0f;
        switch (sanitized.verticalAlign)
        {
        case VerticalAlign::Top:
            top = 0.0f;
            break;
        case VerticalAlign::Middle:
            top = blockHeight * 0.5f;
            break;
        case VerticalAlign::Bottom:
            top = blockHeight;
            break;
        case VerticalAlign::Baseline:
            top = drop.front();
            break;
        }

        float minX = 0.0f;
        float maxX = 0.0f;
        for (std::size_t i = 0; i < layout.lines.size(); ++i)
        {
            LineInfo &line = layout.lines[i];
            switch (sanitized.horizontalAlign)
            {
            case HorizontalAlign::Left:
                line.x = 0.0f;
                break;
            case HorizontalAlign::Center:
                line.x = -line.width * 0.5f;
                break;
            case HorizontalAlign::Right:
                line.x = -line.width;
                break;
            }
            line.baseline = top - drop[i];
            line.bottom = line.baseline + descent * line.scale;

            for (std::size_t q = line.firstQuad; q < line.firstQuad + line.quadCount; ++q)
            {
                Rect &rect = layout.quads[q].position;
                rect.minX += line.x;
                rect.maxX += line.x;
                rect.minY += line.baseline;
                rect.maxY += line.baseline;
            }

            if (i == 0)
            {
                minX = line.x;
                maxX = line.x + line.width;
            }
            else
            {
                minX = std::min(minX, line.x);
                maxX = std::max(maxX, line.x + line.width);
            }
        }

        layout.bounds = Rect{minX, top - blockHeight, maxX, top};
        return layout;
    }
}

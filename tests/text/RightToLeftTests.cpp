#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <text/AtlasFile.hpp>
#include <text/FontAtlas.hpp>
#include <text/Shaper.hpp>
#include <text/TextLayout.hpp>

#include "TextTestSupport.hpp"

// Arabic and Persian text, and text that runs from the right (issue #656; docs/text.html#arabic). The font is a subset of
// Vazirmatn (tests/assets/fonts), which has Arabic, Persian and Latin letters.
using namespace N2Engine::Text;
using namespace TextTestSupport;

namespace
{
    // Arabic letters as UTF-8
    const std::string kAlef = "\xD8\xA7";
    const std::string kBeh = "\xD8\xA8";
    const std::string kLam = "\xD9\x84";
    const std::string kSeen = "\xD8\xB3";
    const std::string kFatha = "\xD9\x8E"; // a mark
    const std::string kNonJoiner = "\xE2\x80\x8C";
    const std::string kRightToLeftMark = "\xE2\x80\x8F";
    const std::string kHebrewAlef = "\xD7\x90";

    const std::vector<char> &FontFile()
    {
        static const std::vector<char> file = []
        {
            std::ifstream in(std::string(N2_TEXT_TEST_FONTS) + "/Vazirmatn-subset.ttf", std::ios::binary);
            return std::vector<char>(std::istreambuf_iterator<char>(in), {});
        }();
        return file;
    }

    AtlasSettings ArabicSettings()
    {
        AtlasSettings settings = SmallSettings();
        settings.charset = Charset::Arabic;
        return settings;
    }

    const SdfFont *ArabicFont(const FontBackendKind kind)
    {
        static std::map<FontBackendKind, std::unique_ptr<SdfFont>> fonts;
        auto &font = fonts[kind];
        if (!font)
        {
            const auto backend = CreateFontBackend(kind);
            font = backend ? SdfFont::Create(*backend, std::as_bytes(std::span(FontFile())), ArabicSettings()) : nullptr;
        }
        return font.get();
    }

    float Middle(const GlyphQuad &quad)
    {
        return (quad.position.minX + quad.position.maxX) * 0.5f;
    }

    class RightToLeftTest : public ::testing::TestWithParam<FontBackendKind>
    {
    protected:
        void SetUp() override
        {
            if (!IsShapingInBuild())
            {
                GTEST_SKIP() << "the textshaping module is not in this build";
            }
            font = ArabicFont(GetParam());
            ASSERT_NE(font, nullptr);
        }

        TextLayout Lay(const std::string_view text, const LayoutOptions &options = {}) const { return LayoutText(*font, text, options); }

        /// The source of each quad as the eye meets them from left to right: a letter for each byte offset in `text`
        std::string Seen(const std::string_view text, const std::string_view names) const
        {
            std::vector<GlyphQuad> quads = Lay(text).quads;
            std::ranges::sort(quads, {}, Middle);
            std::string seen;
            for (const GlyphQuad &quad : quads)
            {
                seen += names[quad.cluster];
            }
            return seen;
        }

        const SdfFont *font = nullptr;
    };
}

TEST_P(RightToLeftTest, ALetterTakesTheFormOfItsPlaceInTheWord)
{
    const TextLayout word = Lay(kBeh + kBeh + kBeh);
    ASSERT_EQ(word.quads.size(), 3u);
    const GlyphQuad alone = Lay(kBeh).quads.at(0);
    EXPECT_NE(word.quads[0].uv, word.quads[1].uv) << "first and middle";
    EXPECT_NE(word.quads[1].uv, word.quads[2].uv) << "middle and last";
    EXPECT_NE(word.quads[0].uv, alone.uv);
    EXPECT_TRUE(word.missingCodepoints.empty());
    // A letter that joins nothing after it splits the word
    EXPECT_EQ(Lay(kAlef + kBeh).quads.at(1).uv, alone.uv);
}

TEST_P(RightToLeftTest, LamAndAlefAreOneGlyph)
{
    const TextLayout layout = Lay(kLam + kAlef);
    ASSERT_EQ(layout.quads.size(), 1u);
    EXPECT_EQ(layout.quads[0].cluster, 0u);
    EXPECT_EQ(layout.quads[0].codepoint, char32_t{0x0644});
}

TEST_P(RightToLeftTest, AMarkSitsOnItsLetterAndTakesNoRoom)
{
    const TextLayout marked = Lay(kSeen + kFatha);
    ASSERT_GE(marked.quads.size(), 2u); // the letter may have parts of its own
    const GlyphQuad &letter = marked.quads.front();
    const GlyphQuad &mark = marked.quads.back();
    EXPECT_GT(Middle(mark), letter.position.minX);
    EXPECT_LT(Middle(mark), letter.position.maxX);
    EXPECT_GT(mark.position.maxY, letter.position.maxY);
    EXPECT_NEAR(marked.lines.at(0).width, Lay(kSeen).lines.at(0).width, 1e-5f);
}

TEST_P(RightToLeftTest, ThePersianNonJoinerSplitsAWordAndIsNotDrawn)
{
    const TextLayout split = Lay(kBeh + kNonJoiner + kBeh);
    ASSERT_EQ(split.quads.size(), 2u);
    EXPECT_TRUE(split.missingCodepoints.empty());
    EXPECT_EQ(split.quads[0].uv, Lay(kBeh).quads.at(0).uv) << "as if alone";
    EXPECT_NE(Lay(kBeh + kBeh).quads.at(0).uv, split.quads[0].uv);
}

TEST_P(RightToLeftTest, TheOrderOnALine)
{
    // Capitals stand for Arabic letters (two bytes each, named at the first)
    EXPECT_EQ(Seen(kAlef + kBeh + " " + kSeen, "A-B- S-"), "SBA");
    EXPECT_EQ(Seen(kAlef + " ab 12", "A- ab 12"), "ab12A") << "Latin letters and numbers run from the left";
    EXPECT_EQ(Seen("ab " + kAlef + kBeh + " cd", "ab A-B- cd"), "abBAcd") << "the first letter decides for the line";
    EXPECT_EQ(Seen("12 " + kAlef + " ab", "12 A- ab"), "abA12") << "a number doesn't";
    EXPECT_EQ(Seen(kRightToLeftMark + "ab " + kAlef, "---ab A-"), "Aab") << "a mark does, and is not drawn";
    EXPECT_EQ(Seen(kHebrewAlef + "1", "H-1"), "1H") << "Hebrew runs from the right too";
}

TEST_P(RightToLeftTest, QuadsComeInTheOrderOfTheText)
{
    const TextLayout layout = Lay(kAlef + kBeh + " ab " + kSeen + kFatha + "\n" + kBeh);
    EXPECT_TRUE(std::ranges::is_sorted(layout.quads, {}, &GlyphQuad::cluster)) << "so a text can appear letter by letter";
    EXPECT_EQ(layout.lines.at(1).firstQuad + layout.lines.at(1).quadCount, layout.quads.size());
}

TEST_P(RightToLeftTest, BracketsTurnRound)
{
    const TextLayout arabic = Lay(kAlef + "(" + kAlef + ")");
    const TextLayout latin = Lay("()");
    EXPECT_EQ(arabic.quads.at(1).uv, latin.quads.at(1).uv) << "the opening bracket looks like a closing one";
    EXPECT_EQ(arabic.quads.at(3).uv, latin.quads.at(0).uv);
    EXPECT_EQ(arabic.quads.at(1).codepoint, U'(');
    EXPECT_GT(arabic.quads.at(1).position.minX, arabic.quads.at(3).position.minX);
}

TEST_P(RightToLeftTest, LinesWrapInTheOrderOfTheText)
{
    const std::string word = kSeen + kBeh + kSeen;
    const float width = Lay(word).lines.at(0).width;
    LayoutOptions options;
    options.maxWidth = width * 2.5f;
    const TextLayout layout = Lay(word + " " + word + " " + word + " 12", options);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_EQ(layout.lines[0].byteBegin, 0u);
    EXPECT_EQ(layout.lines[0].byteEnd, 14u) << "the space stays on the line it follows";
    EXPECT_EQ(layout.lines[1].byteBegin, 14u);
    for (const LineInfo &line : layout.lines)
    {
        EXPECT_TRUE(line.rightToLeft);
        EXPECT_LE(line.width, options.maxWidth);
    }
    // The space at the end, which is at the left here, neither takes room nor moves the line
    const float leftmost = std::min_element(layout.quads.begin(), layout.quads.begin() + 6, [](const auto &a, const auto &b)
    {
        return a.position.minX < b.position.minX;
    })->position.minX;
    EXPECT_NEAR(leftmost, Lay(word).quads.at(2).position.minX, 1e-4f);

    // A word wider than the line breaks between letters, never between a letter and its mark
    options.maxWidth = width * 0.5f;
    const TextLayout broken = Lay(kSeen + kFatha + kSeen + kFatha + kSeen + kFatha, options);
    EXPECT_GT(broken.lines.size(), 1u);
    for (const LineInfo &line : broken.lines)
    {
        EXPECT_EQ(line.byteBegin % 4, 0u);
    }
}

TEST_P(RightToLeftTest, StartAndEndFollowTheText)
{
    LayoutOptions options;
    options.horizontalAlign = HorizontalAlign::Start;
    EXPECT_FLOAT_EQ(Lay("ab", options).bounds.minX, 0.0f);
    EXPECT_FLOAT_EQ(Lay(kAlef + kBeh, options).bounds.maxX, 0.0f);
    options.horizontalAlign = HorizontalAlign::End;
    EXPECT_FLOAT_EQ(Lay("ab", options).bounds.maxX, 0.0f);
    EXPECT_FLOAT_EQ(Lay(kAlef + kBeh, options).bounds.minX, 0.0f);
    options.horizontalAlign = HorizontalAlign::Left;
    EXPECT_FLOAT_EQ(Lay(kAlef + kBeh, options).bounds.minX, 0.0f) << "Left is left for every text";
    EXPECT_EQ(ResolveAlign(HorizontalAlign::Start, "1. " + kAlef), HorizontalAlign::Right);
    EXPECT_EQ(ResolveAlign(HorizontalAlign::Center, kAlef), HorizontalAlign::Center);
}

TEST_P(RightToLeftTest, LetterSpacingDoesNotTearAWord)
{
    LayoutOptions options;
    options.letterSpacing = 0.5f;
    EXPECT_FLOAT_EQ(Lay(kBeh + kBeh, options).lines.at(0).width, Lay(kBeh + kBeh).lines.at(0).width);
    EXPECT_GT(Lay(kHebrewAlef + kHebrewAlef, options).lines.at(0).width, Lay(kHebrewAlef + kHebrewAlef).lines.at(0).width);
}

TEST_P(RightToLeftTest, TabStopsAreMeasuredFromTheSideTheLineBeginsAt)
{
    const TextLayout one = Lay(kAlef + "\t" + kBeh);
    const TextLayout two = Lay(kAlef + kAlef + "\t" + kBeh);
    const auto fromRight = [](const TextLayout &layout) { return layout.lines.at(0).width - layout.quads.back().position.maxX; };
    EXPECT_NEAR(fromRight(one), fromRight(two), 1e-4f);
}

TEST_P(RightToLeftTest, OtherTextIsLaidOutAsWithoutTheModule)
{
    LayoutOptions basic;
    basic.maxWidth = 6.0f;
    LayoutOptions usual = basic;
    basic.shaper = &GetBasicShaper();
    for (const std::string text : {"AVATAR Tag 12 (ab) - wrap this line\tplease", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x80\x82\xEA\xB0\x80 x"})
    {
        const TextLayout a = Lay(text, basic);
        const TextLayout b = Lay(text, usual);
        ASSERT_EQ(a.quads.size(), b.quads.size());
        ASSERT_EQ(a.lines.size(), b.lines.size());
        for (std::size_t i = 0; i < a.quads.size(); ++i)
        {
            EXPECT_EQ(a.quads[i].position, b.quads[i].position);
        }
    }
}

TEST_P(RightToLeftTest, TheAtlasHoldsTheJoinedFormsAndKeepsThemInItsFile)
{
    const auto font = std::as_bytes(std::span(FontFile()));
    AtlasSettings plain = ArabicSettings();
    plain.joinedForms = false;
    const auto backend = CreateFontBackend(GetParam());
    const auto without = SdfFont::Create(*backend, font, plain);
    ASSERT_NE(without, nullptr);
    const FontAtlas &atlas = this->font->GetAtlas();
    EXPECT_GT(atlas.GetGlyphs().size(), without->GetAtlas().GetGlyphs().size());
    EXPECT_EQ(atlas.GetCharacterCount(), without->GetAtlas().GetCharacterCount());
    EXPECT_NE(MakeAtlasKey(font, GetParam(), ArabicSettings()), MakeAtlasKey(font, GetParam(), plain));
    AtlasSettings latin = plain;
    latin.charset = Charset::Latin1;
    AtlasSettings latinJoined = latin;
    latinJoined.joinedForms = true;
    EXPECT_EQ(MakeAtlasKey(font, GetParam(), latin), MakeAtlasKey(font, GetParam(), latinJoined)) << "no Arabic, no difference";

    std::string error;
    const auto read = FontAtlas::ReadBody(atlas.WriteBody(), ArabicSettings(), error);
    ASSERT_TRUE(read) << error;
    EXPECT_EQ(read->GetPixels(), atlas.GetPixels());
    EXPECT_EQ(read->GetGlyphs().size(), atlas.GetGlyphs().size());
}

TEST_P(RightToLeftTest, AFontWithoutArabicShowsItsMissingGlyph)
{
    const auto latin = MakeFont(GetParam());
    ASSERT_NE(latin, nullptr);
    const TextLayout layout = LayoutText(*latin, kAlef + "a" + kBeh);
    EXPECT_EQ(layout.quads.size(), 3u);
    EXPECT_EQ(layout.missingCodepoints, (std::vector<char32_t>{0x0627, 0x0628}));
}

TEST_P(RightToLeftTest, NoTextIsTooStrange)
{
    // Every pair of: letters, marks without a letter, controls that are never closed, a paragraph separator, half a character
    const std::vector<std::string> parts{kAlef, kBeh, kFatha, kNonJoiner, kRightToLeftMark, "\xE2\x81\xA7", "\xE2\x80\xAE", "\xE2\x80\xA9",
                                         "\xE2\x81\xA9", "\xD8", "\t", " ", "a", "1", "(", "\n", kHebrewAlef};
    LayoutOptions narrow;
    narrow.maxWidth = 0.3f;
    for (const std::string &a : parts)
    {
        for (const std::string &b : parts)
        {
            const std::string text = a + b + a + b;
            for (const LayoutOptions &options : {LayoutOptions{}, narrow})
            {
                const TextLayout layout = Lay(text, options);
                ASSERT_FALSE(layout.lines.empty());
                EXPECT_EQ(layout.lines.back().byteEnd, text.size());
                for (const GlyphQuad &quad : layout.quads)
                {
                    EXPECT_LT(quad.cluster, text.size());
                }
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Backends, RightToLeftTest, ::testing::ValuesIn(Backends()), BackendName);

TEST(TextShapingModuleTest, WithoutItTextRunsFromTheLeft)
{
    if (IsShapingInBuild())
    {
        GTEST_SKIP() << "the textshaping module is in this build";
    }
    const SdfFont *font = ArabicFont(GetDefaultFontBackendKind());
    ASSERT_NE(font, nullptr);
    const TextLayout layout = LayoutText(*font, kBeh + kBeh);
    ASSERT_EQ(layout.quads.size(), 2u);
    EXPECT_EQ(layout.quads[0].uv, layout.quads[1].uv);
    EXPECT_LT(layout.quads[0].position.minX, layout.quads[1].position.minX);
    EXPECT_EQ(ResolveAlign(HorizontalAlign::Start, kBeh), HorizontalAlign::Left);
}

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <text/AtlasFile.hpp>

#include "TextTestSupport.hpp"

// Atlases as files (issue #654; docs/text.html#stored-atlases)
using namespace N2Engine::Text;
using namespace TextTestSupport;

namespace
{
    std::optional<FontAtlas> ReadFile(const std::vector<std::uint8_t> &file, const AtlasSettings &settings, std::string *error = nullptr)
    {
        const auto header = AtlasFileHeader::Read(file);
        return header ? ReadAtlasBody(*header, std::span(file).subspan(AtlasFileHeader::kSize), settings, error) : std::nullopt;
    }

    class AtlasFileTest : public ::testing::TestWithParam<FontBackendKind>
    {
    };
}

TEST_P(AtlasFileTest, AnAtlasComesBackAsItWas)
{
    const auto font = MakeFont(GetParam());
    ASSERT_NE(font, nullptr);
    const FontAtlas &made = font->GetAtlas();
    const AtlasKey key = MakeAtlasKey(GetDefaultFontData(), GetParam(), SmallSettings());
    const std::vector<std::uint8_t> file = WriteAtlasFile(made, key);
    ASSERT_EQ(AtlasFileHeader::Read(file)->key, key);

    std::string error;
    const auto read = ReadFile(file, SmallSettings(), &error);
    ASSERT_TRUE(read) << error;
    EXPECT_EQ(read->GetWidth(), made.GetWidth());
    EXPECT_EQ(read->GetHeight(), made.GetHeight());
    EXPECT_EQ(read->GetPixels(), made.GetPixels());
    EXPECT_EQ(read->GetSettings().basePx, made.GetSettings().basePx);
    ASSERT_EQ(read->GetGlyphs().size(), made.GetGlyphs().size());
    for (std::size_t i = 0; i < made.GetGlyphs().size(); ++i)
    {
        const AtlasGlyph &a = made.GetGlyphs()[i];
        const AtlasGlyph &b = read->GetGlyphs()[i];
        EXPECT_EQ(a.glyph, b.glyph);
        EXPECT_EQ(a.codepoint, b.codepoint);
        EXPECT_EQ(a.advance, b.advance);
        EXPECT_EQ(std::memcmp(&a.plane, &b.plane, sizeof(a.plane)), 0);
        EXPECT_EQ(std::memcmp(&a.uv, &b.uv, sizeof(a.uv)), 0);
        EXPECT_EQ(read->FindGlyphId(a.codepoint), made.FindGlyphId(a.codepoint));
    }
    ASSERT_NE(read->GetFallbackGlyph(), nullptr);
    EXPECT_EQ(read->GetFallbackGlyph()->glyph, made.GetFallbackGlyph()->glyph);
    EXPECT_EQ(WriteAtlasFile(*read, key), file);
}

TEST_P(AtlasFileTest, DamageIsFoundWithoutReadingPastTheEnd)
{
    const auto font = MakeFont(GetParam());
    ASSERT_NE(font, nullptr);
    const std::vector<std::uint8_t> file = WriteAtlasFile(font->GetAtlas(), AtlasKey{});
    for (const std::size_t size : {std::size_t{0}, AtlasFileHeader::kSize - 1, AtlasFileHeader::kSize, file.size() / 2, file.size() - 1})
    {
        EXPECT_FALSE(ReadFile({file.begin(), file.begin() + static_cast<std::ptrdiff_t>(size)}, SmallSettings())) << size;
    }
    std::vector<std::uint8_t> changed = file;
    changed.back() ^= 1;
    std::string error;
    EXPECT_FALSE(ReadFile(changed, SmallSettings(), &error));
    EXPECT_FALSE(error.empty());

    // A body whose checksum fits but whose numbers don't (ReadBody is behind the checksum): every early word in turn
    const std::vector<std::uint8_t> body = font->GetAtlas().WriteBody();
    for (std::size_t at = 0; at < 600; at += 4)
    {
        std::vector<std::uint8_t> wrong = body;
        std::memset(wrong.data() + at, 0xFF, 4);
        const auto read = FontAtlas::ReadBody(wrong, SmallSettings(), error);
        if (at < 16)
        {
            EXPECT_FALSE(read) << at;
        }
    }
}

TEST_P(AtlasFileTest, TheKeyFollowsWhatTheAtlasIsMadeFrom)
{
    const auto font = GetDefaultFontData();
    const AtlasSettings settings = SmallSettings();
    const AtlasKey key = MakeAtlasKey(font, GetParam(), settings);
    EXPECT_EQ(MakeAtlasKey(font, GetParam(), settings), key);
    EXPECT_NE(MakeAtlasKey(font.first(font.size() - 1), GetParam(), settings), key);
    EXPECT_NE(MakeAtlasKey(font, GetParam() == FontBackendKind::FreeType ? FontBackendKind::StbTrueType : FontBackendKind::FreeType,
                           settings), key);
    const auto with = [&](const auto change)
    {
        AtlasSettings other = settings;
        change(other);
        return MakeAtlasKey(font, GetParam(), other);
    };
    EXPECT_NE(with([](AtlasSettings &s) { s.basePx = 17.0f; }), key);
    EXPECT_NE(with([](AtlasSettings &s) { s.spreadPx = 3; }), key);
    EXPECT_NE(with([](AtlasSettings &s) { s.paddingPx = 3; }), key);
    EXPECT_NE(with([](AtlasSettings &s) { s.charset = Charset::Latin1; }), key);
    EXPECT_NE(with([](AtlasSettings &s) { s.charset = Charset::All; }), key);
    EXPECT_NE(with([](AtlasSettings &s) { s.extraChars = U"\u00E9"; }), key);
    EXPECT_EQ(with([](AtlasSettings &s) { s.extraChars = U"BA"; }), key) << "characters the charset has already";
}

TEST_P(AtlasFileTest, EveryCharacterOfAFont)
{
    AtlasSettings settings = SmallSettings();
    settings.charset = Charset::All;
    const auto font = MakeFont(GetParam(), settings);
    ASSERT_NE(font, nullptr);
    for (char32_t c = 0x20; c < 0x3000; ++c)
    {
        const bool control = c >= 0x7F && c < 0xA0;
        EXPECT_EQ(font->GetAtlas().FindGlyphId(c).has_value(), !control && font->GetFace().FindGlyph(c).has_value())
            << static_cast<std::uint32_t>(c);
    }
}

INSTANTIATE_TEST_SUITE_P(Backends, AtlasFileTest, ::testing::ValuesIn(Backends()), BackendName);

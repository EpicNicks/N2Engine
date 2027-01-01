#include "text/AtlasFile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <string_view>
#include <utility>

#include "ComplexText.hpp"

namespace N2Engine::Text
{
    namespace
    {
        constexpr std::string_view kMagic{"N2ATLAS\0", 8};
        constexpr std::size_t kCountsSize = 16;
        constexpr std::size_t kGlyphSize = 44;
        constexpr std::size_t kCodepointSize = 8;
        constexpr std::uint32_t kMaxGlyphs = 65536;

        class Writer
        {
        public:
            explicit Writer(std::vector<std::uint8_t> &out) : _out(out) {}

            void U32(const std::uint32_t value)
            {
                for (int shift = 0; shift < 32; shift += 8)
                {
                    _out.push_back(static_cast<std::uint8_t>(value >> shift));
                }
            }
            void F32(const float value) { U32(std::bit_cast<std::uint32_t>(value)); }

        private:
            std::vector<std::uint8_t> &_out;
        };

        /// The caller checks that there are enough bytes
        class Reader
        {
        public:
            explicit Reader(const std::uint8_t *at) : _at(at) {}

            std::uint32_t U32()
            {
                const std::uint32_t value = _at[0] | _at[1] << 8 | _at[2] << 16 | static_cast<std::uint32_t>(_at[3]) << 24;
                _at += 4;
                return value;
            }
            float F32() { return std::bit_cast<float>(U32()); }

        private:
            const std::uint8_t *_at;
        };

        std::uint32_t Crc32(const std::span<const std::uint8_t> data)
        {
            static const std::array<std::uint32_t, 256> table = []
            {
                std::array<std::uint32_t, 256> made{};
                for (std::uint32_t n = 0; n < made.size(); ++n)
                {
                    std::uint32_t c = n;
                    for (int k = 0; k < 8; ++k)
                    {
                        c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    }
                    made[n] = c;
                }
                return made;
            }();
            std::uint32_t crc = 0xFFFFFFFFu;
            for (const std::uint8_t byte : data)
            {
                crc = table[(crc ^ byte) & 0xFF] ^ (crc >> 8);
            }
            return crc ^ 0xFFFFFFFFu;
        }

        /// Two 64-bit mixes over the same words: fast for a font of several megabytes, and the same on every machine
        class Hasher
        {
        public:
            void Add(const std::uint64_t word)
            {
                _a = std::rotl((_a ^ word) * 0x9E3779B185EBCA87ull, 31);
                _b = std::rotl((_b + word) * 0xC2B2AE3D27D4EB4Full, 27) ^ (_b >> 32);
            }

            void Add(const std::span<const std::byte> bytes)
            {
                Add(static_cast<std::uint64_t>(bytes.size()));
                for (std::size_t i = 0; i < bytes.size(); i += 8)
                {
                    std::uint64_t word = 0;
                    const std::size_t count = std::min<std::size_t>(8, bytes.size() - i);
                    for (std::size_t j = 0; j < count; ++j)
                    {
                        word |= static_cast<std::uint64_t>(bytes[i + j]) << (8 * j);
                    }
                    Add(word);
                }
            }

            [[nodiscard]] AtlasKey Finish() const
            {
                AtlasKey key{};
                const std::array<std::uint64_t, 2> lanes{Mix(_a ^ std::rotl(_b, 17)), Mix(_b + _a)};
                for (std::size_t i = 0; i < key.size(); ++i)
                {
                    key[i] = static_cast<std::uint8_t>(lanes[i / 8] >> (8 * (i % 8)));
                }
                return key;
            }

        private:
            static std::uint64_t Mix(std::uint64_t value)
            {
                value = (value ^ (value >> 33)) * 0xFF51AFD7ED558CCDull;
                value = (value ^ (value >> 33)) * 0xC4CEB9FE1A85EC53ull;
                return value ^ (value >> 33);
            }

            std::uint64_t _a = 0x243F6A8885A308D3ull;
            std::uint64_t _b = 0x13198A2E03707344ull;
        };

        /// What a pixel is likely to be from those to its left and above. A distance field is smooth, so the differences
        /// compress a quarter smaller than the pixels.
        std::uint8_t Predict(const std::uint8_t *pixel, const int x, const int y, const std::size_t stride)
        {
            const int left = x > 0 ? pixel[-1] : 0;
            const int above = y > 0 ? *(pixel - stride) : 0;
            const int corner = x > 0 && y > 0 ? *(pixel - stride - 1) : 0;
            return static_cast<std::uint8_t>(std::clamp(left + above - corner, 0, 255));
        }
    }

    AtlasKey MakeAtlasKey(const std::span<const std::byte> font, const FontBackendKind backend, const AtlasSettings &settings)
    {
        Hasher hasher;
        hasher.Add(kRasterizerVersion);
        hasher.Add(static_cast<std::uint64_t>(backend));
        hasher.Add(std::bit_cast<std::uint32_t>(settings.basePx));
        hasher.Add(static_cast<std::uint64_t>(settings.spreadPx));
        hasher.Add(static_cast<std::uint64_t>(settings.paddingPx));
        const bool all = settings.charset == Charset::All;
        hasher.Add(all ? 1u : 0u);
        bool arabic = all; // which may have some
        if (!all) // the characters, however the settings name them
        {
            const std::vector<char32_t> charset = ResolveCharset(settings);
            hasher.Add(static_cast<std::uint64_t>(charset.size()));
            for (const char32_t c : charset)
            {
                hasher.Add(static_cast<std::uint64_t>(c));
                arabic = arabic || Detail::IsJoined(c);
            }
        }
        if (arabic && settings.joinedForms)
        {
            hasher.Add(0x666F726D73u);
        }
        hasher.Add(font);
        return hasher.Finish();
    }

    std::optional<AtlasFileHeader> AtlasFileHeader::Read(const std::span<const std::uint8_t> file)
    {
        if (file.size() < kSize || std::memcmp(file.data(), kMagic.data(), kMagic.size()) != 0)
        {
            return std::nullopt;
        }
        Reader reader(file.data() + kMagic.size());
        const std::uint32_t version = reader.U32();
        const std::uint32_t method = reader.U32();
        if (version != kVersion || method > static_cast<std::uint32_t>(Method::Deflate))
        {
            return std::nullopt;
        }
        AtlasFileHeader header;
        header.method = static_cast<Method>(method);
        std::copy_n(file.data() + 16, header.key.size(), header.key.begin());
        Reader sizes(file.data() + 32);
        header.bodySize = sizes.U32();
        header.bodyCrc = sizes.U32();
        return header.bodySize <= kMaxBodySize ? std::optional(header) : std::nullopt;
    }

    std::vector<std::uint8_t> FontAtlas::WriteBody() const
    {
        std::vector<std::uint8_t> body;
        std::size_t pixels = 0;
        for (const AtlasGlyph &glyph : _glyphs)
        {
            pixels += static_cast<std::size_t>(glyph.pixels.width) * static_cast<std::size_t>(glyph.pixels.height);
        }
        body.reserve(kCountsSize + _glyphs.size() * kGlyphSize + _codepointToGlyph.size() * kCodepointSize + pixels);
        Writer writer(body);
        writer.U32(static_cast<std::uint32_t>(_width));
        writer.U32(static_cast<std::uint32_t>(_height));
        writer.U32(static_cast<std::uint32_t>(_glyphs.size()));
        writer.U32(static_cast<std::uint32_t>(_codepointToGlyph.size()));
        for (const AtlasGlyph &glyph : _glyphs)
        {
            writer.U32(glyph.glyph);
            writer.U32(glyph.codepoint);
            writer.F32(glyph.advance);
            for (const float edge : {glyph.plane.minX, glyph.plane.minY, glyph.plane.maxX, glyph.plane.maxY})
            {
                writer.F32(edge);
            }
            for (const int number : {glyph.pixels.x, glyph.pixels.y, glyph.pixels.width, glyph.pixels.height})
            {
                writer.U32(static_cast<std::uint32_t>(number));
            }
        }
        std::vector<std::pair<char32_t, GlyphId>> codepoints(_codepointToGlyph.begin(), _codepointToGlyph.end());
        std::ranges::sort(codepoints);
        for (const auto &[codepoint, glyph] : codepoints)
        {
            writer.U32(codepoint);
            writer.U32(glyph);
        }
        const auto stride = static_cast<std::size_t>(_width);
        for (const AtlasGlyph &glyph : _glyphs)
        {
            for (int y = 0; y < glyph.pixels.height; ++y)
            {
                const std::uint8_t *row = _pixels.data() + static_cast<std::size_t>(glyph.pixels.y + y) * stride + glyph.pixels.x;
                for (int x = 0; x < glyph.pixels.width; ++x)
                {
                    body.push_back(static_cast<std::uint8_t>(row[x] - Predict(row + x, x, y, stride)));
                }
            }
        }
        return body;
    }

    std::optional<FontAtlas> FontAtlas::ReadBody(const std::span<const std::uint8_t> body, const AtlasSettings &settings,
                                                 std::string &error)
    {
        const auto fail = [&error](const char *reason) -> std::optional<FontAtlas>
        {
            error = reason;
            return std::nullopt;
        };
        if (body.size() < kCountsSize)
        {
            return fail("it is cut short");
        }
        Reader reader(body.data());
        const std::uint32_t width = reader.U32();
        const std::uint32_t height = reader.U32();
        const std::uint32_t glyphCount = reader.U32();
        const std::uint32_t codepointCount = reader.U32();
        if (width == 0 || width > kMaxSize || height == 0 || height > kMaxSize || glyphCount > kMaxGlyphs ||
            codepointCount > kMaxCodepoints)
        {
            return fail("its size is out of range");
        }
        const std::size_t tables = kCountsSize + std::size_t{glyphCount} * kGlyphSize + std::size_t{codepointCount} * kCodepointSize;
        if (body.size() < tables)
        {
            return fail("it is cut short");
        }

        FontAtlas atlas;
        atlas._width = static_cast<int>(width);
        atlas._height = static_cast<int>(height);
        atlas._settings = settings;
        atlas._glyphs.reserve(glyphCount);
        std::size_t pixels = 0;
        for (std::uint32_t i = 0; i < glyphCount; ++i)
        {
            AtlasGlyph glyph;
            glyph.glyph = static_cast<GlyphId>(reader.U32());
            glyph.codepoint = static_cast<char32_t>(reader.U32());
            glyph.advance = reader.F32();
            glyph.plane.minX = reader.F32();
            glyph.plane.minY = reader.F32();
            glyph.plane.maxX = reader.F32();
            glyph.plane.maxY = reader.F32();
            const std::uint32_t x = reader.U32();
            const std::uint32_t y = reader.U32();
            const std::uint32_t w = reader.U32();
            const std::uint32_t h = reader.U32();
            if (x > width || w > width - x || y > height || h > height - y)
            {
                return fail("a glyph lies outside it");
            }
            if (!atlas._glyphs.empty() && glyph.glyph <= atlas._glyphs.back().glyph)
            {
                return fail("its glyphs are out of order");
            }
            for (const float number : {glyph.advance, glyph.plane.minX, glyph.plane.minY, glyph.plane.maxX, glyph.plane.maxY})
            {
                if (!std::isfinite(number))
                {
                    return fail("a glyph's measurement is not a number");
                }
            }
            glyph.pixels.x = static_cast<int>(x);
            glyph.pixels.y = static_cast<int>(y);
            glyph.pixels.width = static_cast<int>(w);
            glyph.pixels.height = static_cast<int>(h);
            atlas.SetUv(glyph);
            pixels += std::size_t{w} * h;
            atlas._glyphIndex.emplace(glyph.glyph, atlas._glyphs.size());
            atlas._glyphs.push_back(glyph);
        }
        for (std::uint32_t i = 0; i < codepointCount; ++i)
        {
            const auto codepoint = static_cast<char32_t>(reader.U32());
            const auto glyph = static_cast<GlyphId>(reader.U32());
            if (!atlas._glyphIndex.contains(glyph) || !atlas._codepointToGlyph.emplace(codepoint, glyph).second)
            {
                return fail("its character table is wrong");
            }
        }
        if (body.size() - tables != pixels)
        {
            return fail("its pixels are not as many as its glyphs need");
        }

        const std::size_t stride = width;
        atlas._pixels.assign(stride * height, 0);
        const std::uint8_t *difference = body.data() + tables;
        for (const AtlasGlyph &glyph : atlas._glyphs)
        {
            for (int y = 0; y < glyph.pixels.height; ++y)
            {
                std::uint8_t *row = atlas._pixels.data() + static_cast<std::size_t>(glyph.pixels.y + y) * stride + glyph.pixels.x;
                for (int x = 0; x < glyph.pixels.width; ++x)
                {
                    row[x] = static_cast<std::uint8_t>(*difference++ + Predict(row + x, x, y, stride));
                }
            }
        }
        atlas.ChooseFallback();
        return atlas;
    }

    std::vector<std::uint8_t> WriteAtlasFile(const FontAtlas &atlas, const AtlasKey &key)
    {
        const std::vector<std::uint8_t> body = atlas.WriteBody();
        std::vector<std::uint8_t> file;
        file.reserve(AtlasFileHeader::kSize + body.size());
        file.insert(file.end(), kMagic.begin(), kMagic.end());
        Writer writer(file);
        writer.U32(AtlasFileHeader::kVersion);
        writer.U32(static_cast<std::uint32_t>(AtlasFileHeader::Method::Stored));
        file.insert(file.end(), key.begin(), key.end());
        writer.U32(static_cast<std::uint32_t>(body.size()));
        writer.U32(Crc32(body));
        file.insert(file.end(), body.begin(), body.end());
        return file;
    }

    std::optional<FontAtlas> ReadAtlasBody(const AtlasFileHeader &header, const std::span<const std::uint8_t> body,
                                           const AtlasSettings &settings, std::string *error)
    {
        std::string reason;
        std::optional<FontAtlas> atlas;
        if (body.size() != header.bodySize || Crc32(body) != header.bodyCrc)
        {
            reason = "its checksum is wrong";
        }
        else
        {
            atlas = FontAtlas::ReadBody(body, settings, reason);
        }
        if (!atlas && error != nullptr)
        {
            *error = std::move(reason);
        }
        return atlas;
    }
}

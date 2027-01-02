#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "text/FontAtlas.hpp"
#include "text/FontBackend.hpp"

// A finished atlas as a file (docs/text.html#stored-atlases), so that a font loads without drawing its glyphs. The same file is
// written by n2build into a game's pack and by the engine into a project's .n2/font-cache.
namespace N2Engine::Text
{
    /// Part of every atlas's key. Raise it with any change that gives other pixels, metrics or places for the same font and
    /// settings: the files written before are then not used any more.
    inline constexpr std::uint32_t kRasterizerVersion = 1;

    /// What an atlas was made from: the font's bytes, the backend, the settings and kRasterizerVersion. It tells versions apart
    /// and is no protection against a file that was made to fit.
    using AtlasKey = std::array<std::uint8_t, 16>;
    [[nodiscard]] AtlasKey MakeAtlasKey(std::span<const std::byte> font, FontBackendKind backend, const AtlasSettings &settings);

    /// The file: this header (little-endian, kSize bytes), then the body as it is or compressed
    struct AtlasFileHeader
    {
        static constexpr std::size_t kSize = 40;
        static constexpr std::uint32_t kVersion = 1;
        /// A larger body is refused before any memory is taken for it
        static constexpr std::uint32_t kMaxBodySize = 80u * 1024 * 1024;

        enum class Method : std::uint32_t
        {
            Stored = 0,
            Deflate = 1, // raw deflate; the text library neither writes nor reads it
        };

        Method method = Method::Stored;
        AtlasKey key{};
        std::uint32_t bodySize = 0; // uncompressed
        std::uint32_t bodyCrc = 0;  // CRC-32 of the uncompressed body

        /// nullopt for anything that is no atlas file of this version
        [[nodiscard]] static std::optional<AtlasFileHeader> Read(std::span<const std::uint8_t> file);
    };

    /// The whole file, its body stored
    [[nodiscard]] std::vector<std::uint8_t> WriteAtlasFile(const FontAtlas &atlas, const AtlasKey &key);

    /// The atlas of an uncompressed body. settings are those the key was made from. nullopt, with the reason in *error, for a
    /// damaged body: every number in it is checked.
    [[nodiscard]] std::optional<FontAtlas> ReadAtlasBody(const AtlasFileHeader &header, std::span<const std::uint8_t> body,
                                                         const AtlasSettings &settings, std::string *error = nullptr);
}

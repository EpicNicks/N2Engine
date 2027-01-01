// The engine's font rasteriser for n2build (docs/text.html#stored-atlases): compiled to ../font-atlas.wasm by
// scripts/build-font-atlas-tool.sh, so that storing atlases needs no compiler on the machine that packages a game. lib/fonts.mjs
// calls it. It holds the text library's own code: nothing here draws.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include <text/AtlasFile.hpp>
#include <text/FontBackend.hpp>
#include <text/Utf8.hpp>

using namespace N2Engine::Text;

namespace
{
    std::vector<std::uint8_t> g_result; // the key, the file, or the reason there is none
    std::uint32_t g_characters = 0;
}

#define N2_EXPORT(name) extern "C" __attribute__((export_name(name)))

N2_EXPORT("allocate") void *Allocate(const std::size_t size)
{
    return std::malloc(size);
}

N2_EXPORT("result") const std::uint8_t *Result()
{
    return g_result.data();
}

N2_EXPORT("resultSize") std::size_t ResultSize()
{
    return g_result.size();
}

/// How many characters the atlas that was made last has
N2_EXPORT("characters") std::uint32_t Characters()
{
    return g_characters;
}

/// keyOnly: the result is the atlas's key. Otherwise the atlas file, its body stored. 0: the result is the reason there is none.
/// charset: 0 ascii, 1 latin1, 2 all, 3 arabic. joinedForms: whether the game has the textshaping module
N2_EXPORT("make") int Make(const std::byte *font, const std::size_t fontSize, const char *extraChars, const std::size_t extraSize,
                          const float basePx, const int spreadPx, const int paddingPx, const int charset, const int joinedForms, const int keyOnly)
{
    AtlasSettings settings;
    settings.basePx = basePx;
    settings.spreadPx = spreadPx;
    settings.paddingPx = paddingPx;
    settings.charset = charset == 0 ? Charset::Ascii : charset == 1 ? Charset::Latin1 : charset == 2 ? Charset::All : Charset::Arabic;
    settings.joinedForms = joinedForms != 0;
    settings.extraChars = DecodeUtf8(std::string_view(extraChars, extraSize));
    const AtlasKey key = MakeAtlasKey({font, fontSize}, GetDefaultFontBackendKind(), settings);
    if (keyOnly != 0)
    {
        g_result.assign(key.begin(), key.end());
        return 1;
    }
    std::string error;
    const auto face = CreateDefaultFontBackend()->LoadFace({font, fontSize}, &error);
    const auto atlas = face ? FontAtlas::Build(*face, settings, &error) : std::nullopt;
    if (!atlas)
    {
        g_result.assign(error.begin(), error.end());
        return 0;
    }
    g_characters = static_cast<std::uint32_t>(atlas->GetCharacterCount());
    g_result = WriteAtlasFile(*atlas, key);
    return 1;
}

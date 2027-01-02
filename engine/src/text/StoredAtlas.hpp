#pragma once

#include <filesystem>
#include <optional>

#include <text/AtlasFile.hpp>

// Finished atlases on disk and in packs (docs/text.html#stored-atlases). Nothing here fails a font: without a usable file, the
// atlas is drawn.
namespace N2Engine::Text
{
    /// Where a project font's atlas may be; both empty for a font that is no asset of the open project
    struct StoredAtlasPaths
    {
        /// The one n2build put into the package: .import/<path below assets>.n2atlas
        std::filesystem::path package;
        /// The one this engine keeps: .n2/font-cache/<path below assets>.n2atlas; empty where nothing is to be written (a pack, or
        /// a package that is a folder)
        std::filesystem::path cache;
    };
    [[nodiscard]] StoredAtlasPaths StoredAtlasPathsOf(const std::filesystem::path &font);

    /// The atlas in a file, if it is there and was made from the same font and settings. A damaged file is logged as a warning, and so is a
    /// package's file that was made from others: a cache's is only an old one.
    [[nodiscard]] std::optional<FontAtlas> ReadStoredAtlas(const std::filesystem::path &file, const AtlasKey &key,
                                                           const AtlasSettings &settings, bool package);

    /// Writes the file in one step (a temporary file, then a rename), over the font's older one. A failure is logged as a warning.
    void WriteStoredAtlas(const std::filesystem::path &file, const FontAtlas &atlas, const AtlasKey &key);
}

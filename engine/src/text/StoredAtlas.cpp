#include "text/StoredAtlas.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <miniz.h>

#include "engine/Logger.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/Vfs.hpp"

namespace N2Engine::Text
{
    namespace fs = std::filesystem;

    namespace
    {
        constexpr std::string_view kExtension = ".n2atlas";
        constexpr std::string_view kTemporary = ".tmp";

        bool HasKey(const fs::path &file, const AtlasKey &key)
        {
            std::vector<std::uint8_t> start(AtlasFileHeader::kSize);
            std::ifstream in(file, std::ios::binary);
            in.read(reinterpret_cast<char *>(start.data()), static_cast<std::streamsize>(start.size()));
            const auto header = in ? AtlasFileHeader::Read(start) : std::nullopt;
            return header && header->key == key;
        }

        /// A package of n2build's that is a folder: the game is the folder "game" beside n2build's marker. Nothing is written
        /// into it: a game's folder may be read-only, and a game that leaves its atlases out chose to draw its fonts.
        bool IsPackageFolder(const fs::path &project)
        {
            std::error_code error;
            return fs::exists(fs::absolute(project, error).lexically_normal().parent_path() / ".n2build-package.json", error);
        }

        /// What a player that was killed while it wrote left behind. A young one may be another player's at work.
        void RemoveOldTemporaries(const fs::path &file)
        {
            std::error_code error;
            const std::string prefix = IO::PathToUtf8(file.filename()) + ".";
            for (fs::directory_iterator entry(file.parent_path(), error), end; !error && entry != end; entry.increment(error))
            {
                const std::string name = IO::PathToUtf8(entry->path().filename());
                std::error_code ignored;
                if (name.starts_with(prefix) && name.ends_with(kTemporary) &&
                    fs::file_time_type::clock::now() - entry->last_write_time(ignored) > std::chrono::hours(1) && !ignored)
                {
                    fs::remove(entry->path(), ignored);
                }
            }
        }
    }

    StoredAtlasPaths StoredAtlasPathsOf(const fs::path &font)
    {
        const IO::ResourceLoader &loader = IO::ResourceLoader::Instance();
        const fs::path assets = loader.GetAssetsRoot();
        if (assets.empty())
        {
            return {};
        }
        std::error_code error;
        fs::path below = fs::absolute(font, error).lexically_normal().lexically_relative(fs::absolute(assets, error).lexically_normal());
        if (below.empty() || *below.begin() == "..")
        {
            return {};
        }
        below += kExtension;
        StoredAtlasPaths paths;
        paths.package = loader.GetMetadataRoot() / below;
#ifndef __EMSCRIPTEN__ // its project folder is in memory
        if (!IO::Vfs::Instance().IsMounted(font) && !IsPackageFolder(loader.GetProjectRoot()))
        {
            paths.cache = loader.GetProjectRoot() / ".n2" / "font-cache" / below;
        }
#endif
        return paths;
    }

    std::optional<FontAtlas> ReadStoredAtlas(const fs::path &file, const AtlasKey &key, const AtlasSettings &settings,
                                             const bool package)
    {
        if (file.empty() || !IO::Vfs::Instance().IsRegularFile(file))
        {
            return std::nullopt;
        }
        const auto damaged = [&file](const std::string_view why) -> std::optional<FontAtlas>
        {
            Logger::Warn(std::format("The stored font atlas {} can't be used: {}. The font is drawn instead, which takes longer",
                                     IO::PathToUtf8(file), why));
            return std::nullopt;
        };
        const auto bytes = IO::Vfs::Instance().ReadBytesCapped(file, AtlasFileHeader::kSize + AtlasFileHeader::kMaxBodySize);
        if (!bytes)
        {
            return damaged(bytes.error());
        }
        const auto header = AtlasFileHeader::Read(*bytes);
        if (!header)
        {
            return damaged("it is no atlas file of this version");
        }
        if (header->key != key)
        {
            return package ? damaged("it was made from another font, other settings or by another version of the engine") : std::nullopt;
        }
        const std::span<const std::uint8_t> data = std::span(*bytes).subspan(AtlasFileHeader::kSize);
        std::string error;
        std::optional<FontAtlas> atlas;
        if (header->method == AtlasFileHeader::Method::Deflate)
        {
            std::vector<std::uint8_t> body(header->bodySize);
            const std::size_t size = tinfl_decompress_mem_to_mem(body.data(), body.size(), data.data(), data.size(), 0);
            if (size != body.size())
            {
                return damaged("its data is damaged");
            }
            atlas = ReadAtlasBody(*header, body, settings, &error);
        }
        else
        {
            atlas = ReadAtlasBody(*header, data, settings, &error);
        }
        return atlas ? std::move(atlas) : damaged(error);
    }

    void WriteStoredAtlas(const fs::path &file, const FontAtlas &atlas, const AtlasKey &key)
    {
        std::error_code error;
        fs::create_directories(file.parent_path(), error);
        fs::path temporary = file;
        temporary += std::format(".{:08x}{:08x}{}", std::random_device{}(), std::random_device{}(), kTemporary);
        bool written = false;
        {
            const std::vector<std::uint8_t> bytes = WriteAtlasFile(atlas, key);
            std::ofstream out(temporary, std::ios::binary);
            out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            out.close();
            written = out.good();
        }
        if (written)
        {
            error.clear();
            fs::rename(temporary, file, error);
            written = !error;
        }
        if (!written)
        {
            std::error_code ignored;
            fs::remove(temporary, ignored);
            // Windows refuses the rename while another player reads the file, which may have written the same one
            if (!HasKey(file, key))
            {
                Logger::Warn(std::format("The font atlas could not be kept as {}{}: the font is drawn again at the next start",
                                         IO::PathToUtf8(file), error ? " (" + error.message() + ")" : ""));
            }
            return;
        }
        RemoveOldTemporaries(file);
    }
}

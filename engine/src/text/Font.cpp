#include "engine/text/Font.hpp"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <text/DefaultFont.hpp>
#include <text/FontBackend.hpp>
#include <text/Utf8.hpp>

#include "engine/Logger.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/Resources.hpp"
#include "engine/io/Vfs.hpp"
#include "text/StoredAtlas.hpp"

namespace N2Engine::Text
{
    namespace
    {
        // Lives here because anything that uses Font links this file. RegisterLoader is public too, for
        // programs that only ever load fonts by path.
        struct FontLoaderRegistrar
        {
            FontLoaderRegistrar()
            {
                Font::RegisterLoader();
            }
        } g_fontLoaderRegistrar;

        std::optional<std::vector<std::byte>> ReadFontFile(const std::filesystem::path &path)
        {
            // Through the virtual filesystem: a folder, or a pack (docs/packs.html)
            const auto read = IO::Vfs::Instance().ReadBytes(path);
            if (!read)
            {
                return std::nullopt;
            }
            std::vector<std::byte> bytes(read->size());
            if (!read->empty())
            {
                std::memcpy(bytes.data(), read->data(), read->size());
            }
            return bytes;
        }

        // A project font's settings come from its .meta; anything else (or a font outside the project) uses
        // the defaults
        AtlasSettings SettingsFor(const std::filesystem::path &path)
        {
            const IO::ResourceLoader &loader = IO::ResourceLoader::Instance();
            if (loader.GetAssetsRoot().empty())
            {
                return {};
            }
            try
            {
                if (const IO::AssetMetadata *meta = loader.GetMetadata(loader.MakeResourcePath(path)))
                {
                    return Font::ParseAtlasSettings(meta->customData);
                }
            }
            catch (const std::exception &)
            {
                // Not a path ResourceLoader can express, so not one of its assets
            }
            return {};
        }

        void WarnBadSetting(const std::string_view key, const nlohmann::json &value, const std::string &expected)
        {
            Logger::Warn(std::format("Font settings: ignoring \"{}\": {} (expected {})", key, value.dump(), expected));
        }
    }

    AtlasSettings Font::ParseAtlasSettings(const nlohmann::json &customData, const AtlasSettings &defaults)
    {
        AtlasSettings settings = defaults;
        if (!customData.is_object())
        {
            return settings;
        }
        const auto fontIt = customData.find("font");
        if (fontIt == customData.end())
        {
            return settings;
        }
        if (!fontIt->is_object())
        {
            WarnBadSetting("font", *fontIt, "an object");
            return settings;
        }
        const nlohmann::json &font = *fontIt;

        if (const auto it = font.find("basePx"); it != font.end())
        {
            if (it->is_number() && it->get<double>() >= FontAtlas::kMinBasePx && it->get<double>() <= FontAtlas::kMaxBasePx)
                settings.basePx = it->get<float>();
            else
                WarnBadSetting("basePx", *it, std::format("a number from {} to {}", FontAtlas::kMinBasePx, FontAtlas::kMaxBasePx));
        }
        if (const auto it = font.find("spreadPx"); it != font.end())
        {
            if (it->is_number_integer() && it->get<long long>() >= 1 && it->get<long long>() <= FontAtlas::kMaxSpreadPx)
                settings.spreadPx = it->get<int>();
            else
                WarnBadSetting("spreadPx", *it, std::format("an integer from 1 to {}", FontAtlas::kMaxSpreadPx));
        }
        if (const auto it = font.find("paddingPx"); it != font.end())
        {
            if (it->is_number_integer() && it->get<long long>() >= 0 && it->get<long long>() <= FontAtlas::kMaxPaddingPx)
                settings.paddingPx = it->get<int>();
            else
                WarnBadSetting("paddingPx", *it, std::format("an integer from 0 to {}", FontAtlas::kMaxPaddingPx));
        }
        if (const auto it = font.find("charset"); it != font.end())
        {
            if (it->is_string() && it->get<std::string>() == "ascii")
                settings.charset = Charset::Ascii;
            else if (it->is_string() && it->get<std::string>() == "latin1")
                settings.charset = Charset::Latin1;
            else if (it->is_string() && it->get<std::string>() == "all")
                settings.charset = Charset::All;
            else if (it->is_string() && it->get<std::string>() == "arabic")
                settings.charset = Charset::Arabic;
            else
                WarnBadSetting("charset", *it, "\"ascii\", \"latin1\", \"arabic\" or \"all\"");
        }
        if (const auto it = font.find("extraChars"); it != font.end())
        {
            if (it->is_string())
                settings.extraChars = DecodeUtf8(it->get<std::string>());
            else
                WarnBadSetting("extraChars", *it, "a string");
        }
        // The spread may be at most half the base size; a larger one only blurs and costs time
        if (settings.spreadPx > MaxSpreadPx(settings.basePx))
        {
            Logger::Warn(std::format("Font settings: spreadPx {} is too large for basePx {}; using {}", settings.spreadPx,
                                     settings.basePx, MaxSpreadPx(settings.basePx)));
            settings.spreadPx = MaxSpreadPx(settings.basePx);
        }
        return settings;
    }

    void Font::RegisterLoader()
    {
        static std::once_flag registered;
        std::call_once(registered, []
        {
            for (const char *extension : {".ttf", ".otf"})
            {
                IO::Resources::Instance().RegisterLoader(extension, LoadFontFromFile);
            }
        });
    }

    std::shared_ptr<Font> Font::CreateFromMemory(const std::span<const std::byte> data, const AtlasSettings &settings,
                                                 const std::string_view debugName)
    {
        auto font = std::make_shared<Font>();
        if (!font->Build(data, settings, debugName))
        {
            return nullptr;
        }
        return font;
    }

    std::shared_ptr<Font> Font::GetDefault()
    {
        // Built once; the atlas takes a moment to rasterise and every caller can share it
        static const std::shared_ptr<Font> defaultFont = []
        {
            auto font = CreateFromMemory(GetDefaultFontData(), AtlasSettings{}, "default font (Noto Sans Regular)");
            if (!font)
            {
                Logger::Error("The embedded default font failed to load; this build is broken, and Font::GetDefault() "
                              "will return null");
                assert(false && "the embedded default font failed to load");
            }
            return font;
        }();
        return defaultFont;
    }

    const AtlasSettings &Font::GetAtlasSettings() const
    {
        static const AtlasSettings defaults;
        return _font ? _font->GetAtlas().GetSettings() : defaults;
    }

    bool Font::Load(const std::filesystem::path &path)
    {
        const auto data = ReadFontFile(path);
        if (!data)
        {
            Logger::Error(std::format("Cannot read font file {}", path.string()));
            return false;
        }
        return Build(*data, SettingsFor(path), path.string(), path);
    }

    bool Font::Build(const std::span<const std::byte> data, const AtlasSettings &settings, const std::string_view debugName,
                     const std::filesystem::path &file)
    {
        const auto backend = CreateDefaultFontBackend();
        if (!backend)
        {
            Logger::Error("No font backend is available");
            return false;
        }

        const auto begin = std::chrono::steady_clock::now();
        std::string error;
        auto face = backend->LoadFace(data, &error);
        std::unique_ptr<SdfFont> font;
        AtlasSource source = AtlasSource::Drawn;
        const StoredAtlasPaths stored = file.empty() ? StoredAtlasPaths{} : StoredAtlasPathsOf(file);
        if (face && !stored.package.empty())
        {
            const AtlasKey key = MakeAtlasKey(data, backend->GetKind(), settings);
            std::optional<FontAtlas> atlas = ReadStoredAtlas(stored.package, key, settings, true);
            source = AtlasSource::Package;
            if (!atlas)
            {
                atlas = ReadStoredAtlas(stored.cache, key, settings, false);
                source = AtlasSource::Cache;
            }
            if (!atlas)
            {
                atlas = FontAtlas::Build(*face, settings, &error);
                source = AtlasSource::Drawn;
                if (atlas && !stored.cache.empty())
                {
                    WriteStoredAtlas(stored.cache, *atlas, key);
                }
            }
            if (atlas)
            {
                font = SdfFont::Create(std::move(face), std::move(*atlas));
            }
        }
        else if (face)
        {
            font = SdfFont::Create(std::move(face), settings, &error);
        }
        if (!font)
        {
            Logger::Error(std::format("Cannot load font {}: {}", debugName, error));
            return false;
        }

        font->SetMissingGlyphHandler([name = std::string(debugName)](const SdfFont &, const char32_t codepoint)
        {
            Logger::Warn(std::format("Font {} has no glyph for U+{:04X}; it draws as the fallback glyph "
                                     "(reported once per font)", name, static_cast<std::uint32_t>(codepoint)));
        });
        _font = std::move(font);
        _source = source;
        if (!stored.package.empty())
        {
            const auto taken = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin);
            Logger::Info(std::format("Font {}: {} glyphs, atlas {} in {} ms", debugName, _font->GetAtlas().GetGlyphs().size(),
                                     source == AtlasSource::Package ? "from the package"
                                     : source == AtlasSource::Cache ? "from .n2/font-cache"
                                                                    : "drawn",
                                     taken.count()));
        }
        return true;
    }

    TextLayout Font::Layout(const std::string_view utf8, const LayoutOptions &options) const
    {
        if (!_font)
        {
            return {};
        }
        return LayoutText(*_font, utf8, options);
    }

    std::shared_ptr<Base::Asset> LoadFontFromFile(const std::filesystem::path &path)
    {
        auto font = std::make_shared<Font>();
        if (!font->Load(path))
        {
            return nullptr;
        }
        return font;
    }
}

#include "engine/config/PlayerConfig.hpp"
#include "engine/FramePacer.hpp"

#include <format>
#include <fstream>
#include <system_error>
#include <utility>

#include <renderer/common/RendererConfig.hpp>

#include "engine/io/ProjectFile.hpp"

namespace N2Engine::Config
{
    namespace
    {
        using Backend = ApplicationOptions::RenderBackend;

        PlayerStartup g_startup;
    }

    bool PlayerConfig::IsRendererName(const std::string_view name)
    {
        return name == "auto" || name == "opengl" || name == "vulkan" || name == "software";
    }

    bool PlayerConfig::IsWindowModeName(const std::string_view name)
    {
        return name == "windowed" || name == "fullscreen" || name == "borderless";
    }

    bool PlayerConfig::IsMaxFrameRate(const std::uint64_t rate)
    {
        return rate == 0 || (rate >= static_cast<std::uint64_t>(FramePacer::kLowestRate) &&
                             rate <= static_cast<std::uint64_t>(FramePacer::kHighestRate));
    }

    std::expected<PlayerConfig::Parsed, std::string> PlayerConfig::Parse(const std::string_view text)
    {
        nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
        if (j.is_discarded())
        {
            return std::unexpected("not valid JSON");
        }
        if (!j.is_object())
        {
            return std::unexpected("not a JSON object");
        }

        Parsed parsed;
        const auto readName = [&](const char *key, bool (*allowed)(std::string_view), const char *expected,
                                  std::optional<std::string> &out)
        {
            const auto it = j.find(key);
            if (it == j.end())
            {
                return;
            }
            if (it->is_string() && allowed(it->get_ref<const std::string &>()))
            {
                out = it->get<std::string>();
            }
            else
            {
                parsed.warnings.push_back(std::format("\"{}\" must be {}; it is ignored", key, expected));
            }
            j.erase(it);
        };
        readName("renderer", &PlayerConfig::IsRendererName, "\"auto\", \"opengl\", \"vulkan\" or \"software\"",
                 parsed.config.renderer);
        readName("windowMode", &PlayerConfig::IsWindowModeName, "\"windowed\", \"fullscreen\" or \"borderless\"",
                 parsed.config.windowMode);
        if (const auto it = j.find("vsync"); it != j.end())
        {
            if (it->is_boolean())
            {
                parsed.config.vsync = it->get<bool>();
            }
            else
            {
                parsed.warnings.emplace_back("\"vsync\" must be true or false; it is ignored");
            }
            j.erase(it);
        }
        if (const auto it = j.find("maxFrameRate"); it != j.end())
        {
            if (it->is_number_unsigned() && IsMaxFrameRate(it->get<std::uint64_t>()))
            {
                parsed.config.maxFrameRate = it->get<int>();
            }
            else
            {
                parsed.warnings.push_back(std::format("\"maxFrameRate\" must be 0 (none) or a whole number from {} to {}; it is ignored",
                                                      FramePacer::kLowestRate, FramePacer::kHighestRate));
            }
            j.erase(it);
        }
        parsed.config.unknownKeys = std::move(j);
        return parsed;
    }

    std::expected<PlayerConfig::Parsed, std::string> PlayerConfig::Load(const std::filesystem::path &file)
    {
        std::error_code error;
        if (!std::filesystem::exists(file, error))
        {
            if (error)
            {
                return std::unexpected(error.message());
            }
            return Parsed{};
        }
        const auto size = std::filesystem::file_size(file, error);
        if (error)
        {
            return std::unexpected(error.message());
        }
        if (size > MaxFileBytes)
        {
            return std::unexpected(std::format("larger than {} bytes", MaxFileBytes));
        }
        std::ifstream in(file, std::ios::binary);
        if (!in)
        {
            return std::unexpected("could not be opened");
        }
        std::string text(static_cast<std::size_t>(size), '\0');
        in.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(in.gcount()));
        // A UTF-8 byte order mark, which some editors write
        if (text.starts_with("\xEF\xBB\xBF"))
        {
            text.erase(0, 3);
        }
        return Parse(text);
    }

    std::string PlayerConfig::ToText() const
    {
        nlohmann::json j = unknownKeys.is_object() ? unknownKeys : nlohmann::json::object();
        if (renderer)
        {
            j["renderer"] = *renderer;
        }
        if (windowMode)
        {
            j["windowMode"] = *windowMode;
        }
        if (vsync)
        {
            j["vsync"] = *vsync;
        }
        if (maxFrameRate)
        {
            j["maxFrameRate"] = *maxFrameRate;
        }
        return j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    }

    std::expected<void, std::string> PlayerConfig::Save(const std::filesystem::path &file) const
    {
        if (const std::filesystem::path folder = file.parent_path(); !folder.empty())
        {
            std::error_code error;
            std::filesystem::create_directories(folder, error);
            if (error)
            {
                return std::unexpected(error.message());
            }
        }
        return IO::WriteTextFileAtomically(file, ToText());
    }

    std::string_view RenderBackendKey(const Backend backend)
    {
        switch (backend)
        {
        case Backend::OPENGL: return "opengl";
        case Backend::VULKAN: return "vulkan";
        case Backend::SOFTWARE: return "software";
        case Backend::WEBGPU: return "webgpu";
        case Backend::NONE: return "none";
        }
        return "none";
    }

    bool VulkanRendererBuilt()
    {
#if N2ENGINE_RENDERER_VULKAN
        return true;
#else
        return false;
#endif
    }

    RendererChoice ChooseRenderer(const std::optional<std::string> &configRenderer,
                                  const std::optional<std::string> &projectRenderer, const bool vulkanBuilt)
    {
        RendererChoice choice;
        std::string name;
        if (configRenderer)
        {
            name = *configRenderer;
            choice.source = RendererSource::ConfigFile;
        }
        else if (projectRenderer)
        {
            name = *projectRenderer;
            choice.source = RendererSource::Project;
        }
        else
        {
            return choice;
        }

        if (name == "software")
        {
            choice.backend = Backend::SOFTWARE;
            return choice;
        }
        if (name == "vulkan" && vulkanBuilt)
        {
            choice.backend = Backend::VULKAN;
            choice.fallbacks = {Backend::OPENGL, Backend::SOFTWARE};
            return choice;
        }
        if (name == "vulkan")
        {
            choice.warnings.emplace_back("This player was built without the Vulkan renderer: using \"auto\" instead");
        }
        else if (name != "auto" && name != "opengl")
        {
            choice.warnings.push_back(
                std::format("A desktop player has no \"{}\" renderer: using \"auto\" instead", name));
        }
        choice.backend = Backend::OPENGL;
        choice.fallbacks = {Backend::SOFTWARE};
        return choice;
    }

    void SetPlayerStartup(PlayerStartup startup)
    {
        g_startup = std::move(startup);
    }

    const PlayerStartup &GetPlayerStartup()
    {
        return g_startup;
    }
}

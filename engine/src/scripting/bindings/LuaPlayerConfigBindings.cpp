#include "engine/scripting/bindings/LuaBindings.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/Application.hpp"
#include "engine/FramePacer.hpp"
#include "engine/Logger.hpp"
#include "engine/Window.hpp"
#include "engine/config/PlayerConfig.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"

#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <tuple>

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        namespace fs = std::filesystem;
        using Config::PlayerConfig;
        using Result = std::tuple<bool, sol::optional<std::string>>;

        // The file the host named (--config), else user://player.json. Empty when there is no user data folder.
        fs::path ConfigPath()
        {
            if (const fs::path &named = Config::GetPlayerStartup().configFile; !named.empty())
            {
                return named;
            }
            return IO::ResourceLoader::Instance().Resolve(
                IO::ResourcePath(std::format("user://{}", PlayerConfig::FileName)));
        }

        // What the file holds now; nothing when it is missing or cannot be read
        PlayerConfig Current()
        {
            const fs::path path = ConfigPath();
            if (path.empty())
            {
                return {};
            }
            auto loaded = PlayerConfig::Load(path);
            return loaded ? std::move(loaded->config) : PlayerConfig{};
        }

        // Reads the file, applies one change and writes it back. A file that cannot be understood is kept beside the new
        // one (.bak) rather than lost.
        template <typename Change>
        Result Update(Change &&change)
        {
            const fs::path path = ConfigPath();
            if (path.empty())
            {
                return {false, std::string("no user data folder")};
            }
            PlayerConfig config;
            if (auto loaded = PlayerConfig::Load(path))
            {
                config = std::move(loaded->config);
            }
            else
            {
                fs::path backup = path;
                backup += ".bak";
                std::error_code error;
                fs::copy_file(path, backup, fs::copy_options::overwrite_existing, error);
                Logger::Warn(std::format("{} could not be read ({}): it is replaced{}", PlayerConfig::FileName,
                                         loaded.error(), error ? "" : ", and a copy is kept as .bak"));
            }
            change(config);
            if (const auto saved = config.Save(path); !saved)
            {
                return {false, saved.error()};
            }
            return {true, sol::nullopt};
        }

        std::string_view SourceName(const Config::RendererSource source)
        {
            switch (source)
            {
            case Config::RendererSource::CommandLine: return "commandLine";
            case Config::RendererSource::ConfigFile: return "config";
            case Config::RendererSource::Project: return "project";
            case Config::RendererSource::Default: return "default";
            case Config::RendererSource::Host: return "host";
            }
            return "host";
        }
    }

    void BindPlayerConfig(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();

        // ===== PlayerConfig (global): this player's start-up settings (player.json) =====
        lua["PlayerConfig"] = lua.create_table_with(
            // The saved settings: { renderer =, windowMode =, vsync =, maxFrameRate = }, each absent when the file does not say
            "Get", [](sol::this_state state) -> sol::table
            {
                const PlayerConfig config = Current();
                sol::table out = sol::state_view(state).create_table();
                if (config.renderer)
                {
                    out["renderer"] = *config.renderer;
                }
                if (config.windowMode)
                {
                    out["windowMode"] = *config.windowMode;
                }
                if (config.vsync)
                {
                    out["vsync"] = *config.vsync;
                }
                if (config.maxFrameRate)
                {
                    out["maxFrameRate"] = *config.maxFrameRate;
                }
                return out;
            },
            // Saves the renderer to start with next time (nil: back to the project's own setting)
            "SetRenderer", [](const sol::optional<std::string> &name) -> Result
            {
                if (name && !PlayerConfig::IsRendererName(*name))
                {
                    return {false, std::format("'{}' is not a renderer: auto, opengl, vulkan or software", *name)};
                }
                if (name && *name == "vulkan" && !Config::VulkanRendererBuilt())
                {
                    return {false, std::string("this build has no Vulkan renderer")};
                }
                return Update([&](PlayerConfig &config)
                {
                    config.renderer = name ? std::optional<std::string>(*name) : std::nullopt;
                });
            },
            // Saves the window mode and, when one is given, applies it now
            "SetWindowMode", [](const sol::optional<std::string> &name) -> Result
            {
                if (name && !PlayerConfig::IsWindowModeName(*name))
                {
                    return {false, std::format("'{}' is not a window mode: windowed, fullscreen or borderless", *name)};
                }
                if (name)
                {
                    Application::GetInstance().GetWindow().SetWindowMode(
                        *name == "fullscreen" ? WindowMode::Fullscreen
                        : *name == "borderless" ? WindowMode::BorderlessWindowed
                                                : WindowMode::Windowed);
                }
                return Update([&](PlayerConfig &config)
                {
                    config.windowMode = name ? std::optional<std::string>(*name) : std::nullopt;
                });
            },
            // Saves vsync and, when a value is given, applies it now
            "SetVSync", [](const sol::optional<bool> enabled) -> Result
            {
                if (enabled)
                {
                    Application::GetInstance().GetWindow().SetVSync(*enabled);
                }
                return Update([&](PlayerConfig &config)
                {
                    config.vsync = enabled ? std::optional<bool>(*enabled) : std::nullopt;
                });
            },
            // Saves the maximum frame rate (0: none) and, when a value is given, applies it now
            "SetMaxFrameRate", [](const sol::optional<int> rate) -> Result
            {
                if (rate && (*rate < 0 || !PlayerConfig::IsMaxFrameRate(static_cast<std::uint64_t>(*rate))))
                {
                    return {false, std::format("{} is not a maximum frame rate: 0 (none), or {} to {}", *rate,
                                               FramePacer::kLowestRate, FramePacer::kHighestRate)};
                }
                if (rate)
                {
                    Application::GetInstance().SetMaxFrameRate(*rate);
                }
                return Update([&](PlayerConfig &config)
                {
                    config.maxFrameRate = rate ? std::optional<int>(*rate) : std::nullopt;
                });
            },
            // The names SetRenderer takes in this build
            "GetRendererOptions", [](sol::this_state state) -> sol::table
            {
                sol::table out = sol::state_view(state).create_table();
                out.add("auto");
                out.add("opengl");
                if (Config::VulkanRendererBuilt())
                {
                    out.add("vulkan");
                }
                out.add("software");
                return out;
            },
            // The renderer drawing now: "opengl", "vulkan", "software", "webgpu" or "none"
            "GetActiveRenderer", []() -> std::string
            {
                return std::string(Config::RenderBackendKey(Application::GetInstance().GetWindow().GetRenderBackend()));
            },
            // What chose it: "commandLine", "config", "project", "default" or "host"
            "GetRendererSource", []() -> std::string
            {
                return std::string(SourceName(Config::GetPlayerStartup().source));
            },
            // True when the renderer asked for did not start and another one is drawing
            "DidRendererFallBack", []() -> bool
            {
                const auto &requested = Config::GetPlayerStartup().requested;
                return requested && *requested != Application::GetInstance().GetWindow().GetRenderBackend();
            },
            // True when a restart would start another renderer than this run asked for. False for a run whose renderer
            // came from --renderer (the next such run ignores the file too) and on a host that does not read it.
            "IsRestartRequired", []() -> bool
            {
                const Config::PlayerStartup &startup = Config::GetPlayerStartup();
                if (!startup.requested || startup.source == Config::RendererSource::CommandLine)
                {
                    return false;
                }
                const Config::RendererChoice next = Config::ChooseRenderer(
                    Current().renderer, startup.projectRenderer, Config::VulkanRendererBuilt());
                return next.backend != *startup.requested;
            },
            // The config file's path
            "GetPath", []() -> std::string
            {
                const std::u8string text = ConfigPath().u8string();
                return std::string(text.begin(), text.end());
            }
        );
    }
}

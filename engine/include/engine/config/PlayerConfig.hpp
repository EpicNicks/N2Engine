#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/config/ApplicationOptions.hpp"

namespace N2Engine::Config
{
    /**
     * A player's own start-up settings, kept in a JSON file (player.json in the project's user:// folder, or the file the
     * desktop player's --config names; docs/build-targets.html#player-config). The player reads it before the window
     * opens; a game changes it through the Lua PlayerConfig table. Every key is optional: an absent one leaves the
     * project's own setting or the engine's default in place.
     */
    struct PlayerConfig
    {
        static constexpr std::string_view FileName = "player.json";
        /// A larger file is refused: it is not one this engine wrote
        static constexpr std::size_t MaxFileBytes = 64 * 1024;

        /// "auto", "opengl", "vulkan" or "software"
        std::optional<std::string> renderer;
        /// "windowed", "fullscreen" or "borderless"
        std::optional<std::string> windowMode;
        std::optional<bool> vsync;
        /// Application::SetMaxFrameRate; 0: none
        std::optional<int> maxFrameRate;
        /// Keys this version does not know, as they were read; ToText writes them back
        nlohmann::json unknownKeys = nlohmann::json::object();

        struct Parsed;

        /// JSON text to settings. An error when it is not a JSON object; a known key with a bad value is left unset and
        /// named in the warnings, so one typo costs one setting.
        [[nodiscard]] static std::expected<Parsed, std::string> Parse(std::string_view text);
        /// The file's settings; a missing file is no settings, an unreadable or invalid one an error
        [[nodiscard]] static std::expected<Parsed, std::string> Load(const std::filesystem::path &file);
        [[nodiscard]] std::string ToText() const;
        /// Writes the file whole (its folder is made when missing)
        [[nodiscard]] std::expected<void, std::string> Save(const std::filesystem::path &file) const;

        [[nodiscard]] static bool IsRendererName(std::string_view name);
        [[nodiscard]] static bool IsWindowModeName(std::string_view name);
        /// 0, or within FramePacer's lowest and highest
        [[nodiscard]] static bool IsMaxFrameRate(std::uint64_t rate);
    };

    struct PlayerConfig::Parsed
    {
        PlayerConfig config;
        std::vector<std::string> warnings;
    };

    /// What decided the renderer a player started with
    enum class RendererSource
    {
        /// --renderer
        CommandLine,
        /// The player config file
        ConfigFile,
        /// The project's build.targets.<platform>.renderer
        Project,
        /// Neither says
        Default,
        /// A host with its own rules (the editor's play mode, lua_project, a test)
        Host,
    };

    /// The renderer to start with, and what to try, in order, when it does not start
    struct RendererChoice
    {
        ApplicationOptions::RenderBackend backend = ApplicationOptions::RenderBackend::SOFTWARE;
        std::vector<ApplicationOptions::RenderBackend> fallbacks;
        RendererSource source = RendererSource::Default;
        std::vector<std::string> warnings;
    };

    /**
     * The desktop player's rule when --renderer is not given: the config file's renderer, else the project's, else the
     * software renderer. "auto" is OpenGL. A GPU renderer falls back (Vulkan to OpenGL, then software), so a setting this
     * machine cannot honour never stops the game from opening. A name a desktop player cannot run ("webgpu", or "vulkan"
     * in a build without it) is a warning and "auto".
     */
    [[nodiscard]] RendererChoice ChooseRenderer(const std::optional<std::string> &configRenderer,
                                                const std::optional<std::string> &projectRenderer, bool vulkanBuilt);

    /// "opengl", "vulkan", "software", "webgpu" or "none"
    [[nodiscard]] std::string_view RenderBackendKey(ApplicationOptions::RenderBackend backend);

    /// Whether this build of the engine holds the Vulkan renderer
    [[nodiscard]] bool VulkanRendererBuilt();

    /// What the host decided at start-up, for the game to ask about (the Lua PlayerConfig table)
    struct PlayerStartup
    {
        /// The config file in use. Empty: user://player.json.
        std::filesystem::path configFile;
        std::optional<std::string> projectRenderer;
        RendererSource source = RendererSource::Host;
        /// The renderer asked for first, before any fallback
        std::optional<ApplicationOptions::RenderBackend> requested;
    };

    /// Set by a player before it runs the game; the default (a host that sets nothing) is RendererSource::Host
    void SetPlayerStartup(PlayerStartup startup);
    [[nodiscard]] const PlayerStartup &GetPlayerStartup();
}

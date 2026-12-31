#include "PlayerOptions.hpp"

#include <charconv>
#include <format>
#include <system_error>

namespace N2Engine::Player
{
    GameLocation ResolveGame(const std::filesystem::path &folderOrPack,
                             const std::function<bool(const std::filesystem::path &)> &isDirectory,
                             const std::function<bool(const std::filesystem::path &)> &isFile)
    {
        if (folderOrPack.extension() == PackExtension && isFile(folderOrPack))
        {
            // game.n2pack: mounted where its folder would be ("game" beside it)
            return {folderOrPack.parent_path() / folderOrPack.stem(), folderOrPack};
        }
        if (!isDirectory(folderOrPack))
        {
            std::filesystem::path pack = folderOrPack;
            pack += PackExtension;
            if (isFile(pack))
            {
                return {folderOrPack, pack};
            }
        }
        return {folderOrPack, {}};
    }

    PluginFolders ResolvePluginFolders(const GameLocation &game, const std::filesystem::path &executableDir,
                                       const std::filesystem::path &defaultGameDir)
    {
        // equivalent: the same folder however it was spelled (relative, a trailing slash, a link, Windows' letter case)
        const auto isGameFolder = [&game](const std::filesystem::path &folder) {
            std::error_code error;
            return !folder.empty() && std::filesystem::equivalent(game.projectDir, folder, error);
        };
        const bool packaged = !game.pack.empty() || isGameFolder(defaultGameDir) ||
                              (!executableDir.empty() && isGameFolder(executableDir / "game"));
        if (packaged)
        {
            return {executableDir, {}};
        }
        return {{}, game.projectDir};
    }

    namespace
    {
        std::optional<RenderBackend> ParseRenderBackend(const std::string_view name)
        {
            if (name == "opengl")
            {
                return RenderBackend::OPENGL;
            }
            if (name == "vulkan")
            {
                // A build with N2ENGINE_RENDERER_VULKAN=OFF still parses it: Window's init then explains there is no Vulkan
                return RenderBackend::VULKAN;
            }
            if (name == "software")
            {
                return RenderBackend::SOFTWARE;
            }
            return std::nullopt;
        }

        /// `--name value` or `--name=value`: the value, advancing i past it; an error when it is missing
        std::expected<std::string_view, std::string> OptionValue(const std::span<const std::string_view> args, std::size_t &i,
                                                                 const std::string_view name)
        {
            const std::string_view arg = args[i];
            if (arg.size() > name.size() && arg[name.size()] == '=')
            {
                return arg.substr(name.size() + 1);
            }
            if (i + 1 >= args.size())
            {
                return std::unexpected(std::format("{} needs a value", name));
            }
            return args[++i];
        }

        bool IsOption(const std::string_view arg, const std::string_view name)
        {
            return arg == name || (arg.starts_with(name) && arg.size() > name.size() && arg[name.size()] == '=');
        }
    }

    std::string PlayerUsage(const std::string_view programName)
    {
        return std::format(
            "Usage: {} [game folder] [--renderer opengl|vulkan|software] [--config FILE] [--console-log] [--frames N]\n"
            "          [--headless] [--scene res://FILE] [--fixed-fps N] [--input FILE]\n"
            "          [--profile FILE ...]\n"
            "  game folder     the folder holding project.n2proj and assets/, or a game.n2pack (default: the 'game'\n"
            "                  folder beside the player, else game.n2pack there)\n"
            "  --renderer      the renderer, over the config file and the project (default: the config file's, else the\n"
            "                  project's build.targets renderer, else software)\n"
            "  --config FILE   the player config file (default: player.json in the game's user data folder)\n"
            "  --console-log   print log lines on the console in a Release build too\n"
            "  --frames N      run N frames, then quit (smoke runs)\n"
            "  --headless      no window: the software renderer draws offscreen (no display or no GPU)\n"
            "  --scene FILE    start with this scene (res://scenes/level2.scene) in place of the project's startupScene\n"
            "  --fixed-fps N   every frame advances the game by 1/N seconds, however long it took\n"
            "  --input FILE    input from a file in place of the keyboard and mouse (docs/profiler.html#input)\n"
            "{}",
            programName, Diagnostics::ProfileUsage());
    }

    std::expected<PlayerOptions, std::string> ParsePlayerArguments(const std::span<const std::string_view> args)
    {
        PlayerOptions options;
        bool haveProject = false;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            const std::string_view arg = args[i];
            if (arg == "--help" || arg == "-h")
            {
                options.help = true;
            }
            else if (IsOption(arg, "--renderer"))
            {
                const auto value = OptionValue(args, i, "--renderer");
                if (!value)
                {
                    return std::unexpected(value.error() + ": opengl, vulkan or software");
                }
                const auto parsed = ParseRenderBackend(*value);
                if (!parsed)
                {
                    return std::unexpected(std::format("Unknown renderer '{}': expected opengl, vulkan or software", *value));
                }
                options.renderBackend = *parsed;
                options.rendererGiven = true;
            }
            else if (IsOption(arg, "--config"))
            {
                const auto value = OptionValue(args, i, "--config");
                if (!value || value->empty() || value->starts_with("--"))
                {
                    return std::unexpected("--config needs a value: a player config file");
                }
                options.configFile = std::filesystem::path(*value);
            }
            else if (arg == "--console-log")
            {
                options.consoleLog = true;
            }
            else if (arg == "--headless")
            {
                options.headless = true;
            }
            else if (IsOption(arg, "--frames"))
            {
                const auto value = OptionValue(args, i, "--frames");
                if (!value)
                {
                    return std::unexpected(value.error() + ": a whole number of frames, 1 or more");
                }
                int frames = 0;
                const auto [end, error] = std::from_chars(value->data(), value->data() + value->size(), frames);
                if (error != std::errc{} || end != value->data() + value->size() || frames < 1)
                {
                    return std::unexpected(std::format("--frames needs a whole number of frames, 1 or more, not '{}'", *value));
                }
                options.frames = frames;
            }
            else if (IsOption(arg, "--scene"))
            {
                const auto value = OptionValue(args, i, "--scene");
                if (!value || !value->starts_with("res://") || !value->ends_with(".scene"))
                {
                    return std::unexpected("--scene needs a scene file of the project: res://scenes/level2.scene");
                }
                options.scene = std::string(*value);
            }
            else if (IsOption(arg, "--fixed-fps"))
            {
                const auto value = OptionValue(args, i, "--fixed-fps");
                int rate = 0;
                if (value)
                {
                    const auto [end, error] = std::from_chars(value->data(), value->data() + value->size(), rate);
                    rate = error == std::errc{} && end == value->data() + value->size() ? rate : 0;
                }
                if (rate < 1 || rate > 1000)
                {
                    return std::unexpected("--fixed-fps needs a whole number of frames a second, 1 to 1000");
                }
                options.fixedFps = rate;
            }
            else if (IsOption(arg, "--input"))
            {
                const auto value = OptionValue(args, i, "--input");
                if (!value || value->empty())
                {
                    return std::unexpected("--input needs a file");
                }
                options.inputFile = std::filesystem::path(*value);
            }
            else if (const auto profile = Diagnostics::ParseProfileOption(args, i, options.profile); !profile || *profile)
            {
                if (!profile)
                {
                    return std::unexpected(profile.error());
                }
            }
            else if (arg.starts_with("-"))
            {
                return std::unexpected(std::format("Unknown option '{}'", arg));
            }
            else if (haveProject)
            {
                return std::unexpected(std::format("More than one game folder: '{}' and '{}'", options.projectDir.string(), arg));
            }
            else
            {
                options.projectDir = std::filesystem::path(arg);
                haveProject = true;
            }
        }
        if (options.headless && options.renderBackend != RenderBackend::SOFTWARE)
        {
            return std::unexpected("--headless draws with the software renderer only: leave --renderer out or say software");
        }
        if (std::string error = Diagnostics::CheckProfileOptions(options.profile); !error.empty())
        {
            return std::unexpected(std::move(error));
        }
        if (options.profile.Given() && options.frames)
        {
            options.profile.request.frames = static_cast<std::uint32_t>(*options.frames);
        }
        return options;
    }

    std::string_view RenderBackendTitle(const RenderBackend backend)
    {
        switch (backend)
        {
        case RenderBackend::OPENGL: return "OpenGL";
        case RenderBackend::VULKAN: return "Vulkan";
        default: return "software";
        }
    }
}

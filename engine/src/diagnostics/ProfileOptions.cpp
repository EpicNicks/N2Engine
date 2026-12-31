#include "engine/diagnostics/ProfileOptions.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <locale>
#include <sstream>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "engine/Application.hpp"
#include "engine/Logger.hpp"

namespace N2Engine::Diagnostics
{
    namespace
    {
        bool IsOption(const std::string_view arg, const std::string_view name)
        {
            return arg == name || (arg.starts_with(name) && arg.size() > name.size() && arg[name.size()] == '=');
        }

        std::expected<std::string_view, std::string> Value(const std::span<const std::string_view> args, std::size_t &i,
                                                           const std::string_view name, const std::string_view what)
        {
            const std::string_view arg = args[i];
            const std::string_view value = arg.size() > name.size() ? arg.substr(name.size() + 1)
                                           : i + 1 < args.size()    ? args[++i]
                                                                    : std::string_view{};
            if (value.empty() || value.starts_with("--"))
            {
                return std::unexpected(std::format("{} needs a value: {}", name, what));
            }
            return value;
        }

        /// All of `text` as a number
        template <typename Number>
        bool ReadNumber(const std::string_view text, Number &number)
        {
            if constexpr (std::is_floating_point_v<Number>)
            {
                // Not from_chars: the C++ libraries of Android's NDK and of older Apple systems have none for these. A
                // stream takes a sign, a space or a word, so only digits and what a decimal needs get there
                if (text.find_first_not_of("0123456789.eE+-") != std::string_view::npos)
                {
                    return false;
                }
                std::istringstream stream{std::string(text)};
                stream.imbue(std::locale::classic()); // a point, whatever the system's language
                return static_cast<bool>(stream >> number) && stream.peek() == std::istringstream::traits_type::eof();
            }
            else
            {
                const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
                return error == std::errc{} && end == text.data() + text.size();
            }
        }

        template <typename Number>
        std::expected<Number, std::string> NumberValue(const std::span<const std::string_view> args, std::size_t &i,
                                                       const std::string_view name, const std::string_view what,
                                                       const Number least, const Number most)
        {
            const auto text = Value(args, i, name, what);
            if (!text)
            {
                return std::unexpected(text.error());
            }
            Number number{};
            // Written so that NaN fails
            if (!ReadNumber(*text, number) || !(number >= least && number <= most))
            {
                return std::unexpected(std::format("{} needs {} from {} to {}, not '{}'", name, what, least, most, *text));
            }
            return number;
        }
    }

    std::expected<bool, std::string> ParseProfileOption(const std::span<const std::string_view> args, std::size_t &i,
                                                        ProfileOptions &options)
    {
        const std::string_view arg = args[i];
        if (IsOption(arg, "--profile"))
        {
            const auto value = Value(args, i, "--profile", "the capture file to write");
            if (!value)
            {
                return std::unexpected(value.error());
            }
            options.file = std::filesystem::path(*value);
            return true;
        }
        const auto number = [&]<typename Number>(const std::string_view name, const std::string_view what, const Number least,
                                                 const Number most, auto store) -> std::expected<bool, std::string>
        {
            options.lastOption = name;
            const auto value = NumberValue<Number>(args, i, name, what, least, most);
            if (!value)
            {
                return std::unexpected(value.error());
            }
            store(*value);
            return true;
        };
        if (IsOption(arg, "--warmup"))
        {
            return number.template operator()<std::uint32_t>("--warmup", "a number of frames", 0u, 1'000'000u,
                                                             [&](const std::uint32_t v) { options.request.warmupFrames = v; });
        }
        if (IsOption(arg, "--profile-seconds"))
        {
            return number.template operator()<double>("--profile-seconds", "a number of seconds", 0.001, 86400.0,
                                                      [&](const double v) { options.request.seconds = v; });
        }
        if (IsOption(arg, "--profile-slower-than"))
        {
            return number.template operator()<double>("--profile-slower-than", "a number of milliseconds", 0.001, 60000.0,
                                                      [&](const double v) { options.request.slowerThanMs = v; });
        }
        if (IsOption(arg, "--profile-frames-before"))
        {
            return number.template operator()<std::uint32_t>("--profile-frames-before", "a number of frames", 0u, 100'000u,
                                                             [&](const std::uint32_t v) { options.request.framesBefore = v; });
        }
        if (IsOption(arg, "--profile-memory"))
        {
            return number.template operator()<std::uint32_t>(
                "--profile-memory", "a number of megabytes", 1u, 4096u, [&](const std::uint32_t v)
                {
                    // For the main thread; every other thread gets an eighth of it
                    options.request.mainEvents = (std::size_t{v} << 20) / sizeof(Profiling::RawEvent);
                    options.request.threadEvents = options.request.mainEvents / 8;
                });
        }
        if (IsOption(arg, "--profile-level"))
        {
            options.lastOption = "--profile-level";
            const auto value = Value(args, i, "--profile-level", "summary, detailed or functions");
            if (!value)
            {
                return std::unexpected(value.error());
            }
            const auto level = Profiling::ReadLevel(*value);
            if (!level)
            {
                return std::unexpected(std::format("--profile-level is summary, detailed or functions, not '{}'", *value));
            }
            options.request.level = *level;
            return true;
        }
        if (arg == "--keep-frame-limits")
        {
            options.lastOption = arg;
            options.keepFrameLimits = true;
            return true;
        }
        return false;
    }

    std::string CheckProfileOptions(const ProfileOptions &options)
    {
        return !options.lastOption.empty() && !options.Given()
                   ? std::format("{} needs --profile FILE", options.lastOption)
                   : std::string{};
    }

    std::string_view ProfileUsage()
    {
        return "  --profile FILE  record a profile of the game into FILE, then quit: read it with n2build profile report.\n"
               "                  --frames N then counts recorded frames; without a limit it records until the game quits\n"
               "  --warmup N      frames that run before the recording begins (default: 0, which records the loading too)\n"
               "  --profile-level summary|detailed|functions   the sections of a frame, every scope (default), or also samples\n"
               "                            of the Lua functions that run\n"
               "  --profile-seconds S       record for S seconds\n"
               "  --profile-slower-than MS  record until a frame takes longer than MS milliseconds, and keep the frames\n"
               "                            around it (--profile-frames-before N: how many before it; default: 30)\n"
               "  --profile-memory MB       memory for the main thread's events (default: 64)\n"
               "  --keep-frame-limits       leave V-sync and the maximum frame rate on while recording\n";
    }

    std::expected<std::string, std::string> FinishProfile(Application &application, const ProfileOptions &options,
                                                          const ProfileEnvironment &environment)
    {
        ProfileRecorder &recorder = application.GetProfileRecorder();
        recorder.Stop();
        const auto capture = recorder.Take();
        if (!capture)
        {
            return std::unexpected(std::format("The game quit before the recording began ({} warm-up frames): no profile was "
                                               "written",
                                               options.request.warmupFrames));
        }
        if (std::string error = WriteProfileCapture(options.file, *capture, environment); !error.empty())
        {
            return std::unexpected(std::move(error));
        }
        return std::format("Profile of {} frames written to {}", capture->frames, options.file.string());
    }

    std::expected<ProfileOptions, std::string> ParseProfileText(const std::string_view text, std::filesystem::path file)
    {
        std::vector<std::string_view> args;
        for (std::size_t at = text.find_first_not_of(' '); at != std::string_view::npos;)
        {
            const std::size_t end = std::min(text.find(' ', at), text.size());
            args.push_back(text.substr(at, end - at));
            at = text.find_first_not_of(' ', end);
        }
        ProfileOptions options;
        options.request.warmupFrames = 60;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            if (IsOption(args[i], "--frames"))
            {
                const auto frames = NumberValue<std::uint32_t>(args, i, "--frames", "a number of frames", 1u, 1'000'000u);
                if (!frames)
                {
                    return std::unexpected(frames.error());
                }
                options.request.frames = *frames;
                continue;
            }
            const auto taken = ParseProfileOption(args, i, options);
            if (!taken)
            {
                return std::unexpected(taken.error());
            }
            if (!*taken || options.Given())
            {
                return std::unexpected(std::format("'{}' is not an option here", args[i]));
            }
        }
        if (options.request.frames == 0 && options.request.seconds == 0.0 && options.request.slowerThanMs == 0.0)
        {
            options.request.frames = 600;
        }
        options.file = std::move(file);
        options.keepFrameLimits = true; // the system asks for the frames
        return options;
    }

    bool DeviceProfile::Begin(Application &application, const std::string_view text, std::filesystem::path file)
    {
        auto options = ParseProfileText(text, std::move(file));
        std::string error = options ? std::string{} : options.error();
        if (options && application.GetProfileRecorder().Begin(options->request, error))
        {
            _options = std::move(*options);
            _running = true;
            Logger::Info("Profiler: a recording begins");
            return true;
        }
        Logger::Error("Profiler: nothing is recorded: " + error);
        return false;
    }

    bool DeviceProfile::Update(Application &application, const std::string &game, const bool ending)
    {
        const ProfileState state = application.GetProfileRecorder().GetState();
        if (!_running || (!ending && state != ProfileState::Finished && state != ProfileState::Idle))
        {
            return false;
        }
        _running = false;
        ProfileEnvironment environment = application.DescribeForProfile();
        environment.host = "player";
        environment.game = game;
        const auto written = FinishProfile(application, _options, environment);
        if (written)
        {
            Logger::Info("Profiler: " + *written);
        }
        else
        {
            Logger::Error("Profiler: " + written.error());
        }
        return written.has_value();
    }
}

#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/diagnostics/ProfileRecorder.hpp"

namespace N2Engine
{
    class Application;
}

namespace N2Engine::Diagnostics
{
    /// The profiler's part of a command line: the desktop player's and the dedicated server's (docs/profiler.html#command-line)
    struct ProfileOptions
    {
        /// --profile FILE; empty: nothing is recorded
        std::filesystem::path file;
        ProfileRequest request;
        /// --keep-frame-limits: V-sync and the maximum frame rate stay as the game and the player's settings have them
        bool keepFrameLimits = false;
        /// An option other than --profile was given: it needs --profile
        std::string lastOption;

        [[nodiscard]] bool Given() const { return !file.empty(); }
    };

    /// Takes args[i] if it is one of the profiler's options (`--name value` or `--name=value`), advancing i past its value:
    /// true. False: another program's option. An error names the bad argument.
    [[nodiscard]] std::expected<bool, std::string> ParseProfileOption(std::span<const std::string_view> args, std::size_t &i,
                                                                      ProfileOptions &options);
    /// After the last argument: an option that needs --profile and has none. Empty: nothing is wrong.
    [[nodiscard]] std::string CheckProfileOptions(const ProfileOptions &options);
    /// Their usage lines, each ending in a newline
    [[nodiscard]] std::string_view ProfileUsage();

    /// Ends the application's recording if it still runs and writes the file, with what the application knows of itself and
    /// what the caller adds to it in `environment`. What happened, for the console, or an error.
    [[nodiscard]] std::expected<std::string, std::string> FinishProfile(Application &application, const ProfileOptions &options,
                                                                        const ProfileEnvironment &environment);

    /// The options as one text, for a player without a command line: a browser's or a phone's
    /// (docs/profiler.html#web-mobile). `--frames 300 --warmup 60 --profile-level functions`; without a limit it is 600
    /// frames after 60. An error names what is wrong.
    [[nodiscard]] std::expected<ProfileOptions, std::string> ParseProfileText(std::string_view text, std::filesystem::path file);

    /**
     * A recording in such a player, whose frames the system asks for and whose game goes on afterwards:
     *
     *   recording.Begin(application, text, file);   // before the game loads
     *   ... after every RunFrame, and once more before EndRun:
     *   if (recording.Update(application, project.name, ended)) { the file is there }
     *
     * What happened, or why there is no recording, is in the log as an Info or an Error line.
     */
    class DeviceProfile
    {
    public:
        bool Begin(Application &application, std::string_view text, std::filesystem::path file);
        /// Writes the file once the recording is over (or `ending`: the game quits). True the one time it was written.
        bool Update(Application &application, const std::string &game, bool ending = false);
        [[nodiscard]] const std::filesystem::path &File() const { return _options.file; }

    private:
        ProfileOptions _options;
        bool _running = false;
    };
}

#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "engine/diagnostics/ProfileRecorder.hpp"

namespace N2Engine::Editor
{
    /**
     * The profiler's recordings of a play host (StartProfile, StopProfile and GetProfile, since 1.54.0;
     * docs/logging-and-editor.html#host-profile). One capture at a time, kept in memory until the next one starts: no file is
     * written, and a client names none. What a capture means is the client's to work out (tools/n2build/lib/profile-analysis.mjs).
     */
    class HostProfile
    {
    public:
        /// The most a GetProfile answer carries
        static constexpr std::uint32_t MaxChunkBytes = 4u * 1024u * 1024u;
        /// The memory a client may ask for, of the host's
        static constexpr std::uint32_t MaxMemoryMb = 256;

        /// What the host is, for the capture's header; called when a recording is over
        using Describe = std::function<Diagnostics::ProfileEnvironment()>;

        HostProfile(Diagnostics::ProfileRecorder &recorder, Describe describe);
        ~HostProfile();
        HostProfile(const HostProfile &) = delete;
        HostProfile &operator=(const HostProfile &) = delete;

        /// A ProfileOptions object of the protocol, checked. An unknown member is an error: a misspelt limit would be none.
        [[nodiscard]] static std::expected<Diagnostics::ProfileRequest, std::string> ParseOptions(const nlohmann::json &options);

        /// Begins a recording, and forgets the capture there was. An error's text, or empty.
        [[nodiscard]] std::string Start(const nlohmann::json &options);
        /// Ends the one that is running
        void Stop();
        /// A game frame is about to run: `deltaSeconds` of game time, or the clock's
        void NoteFrame(std::optional<double> deltaSeconds);

        /// The ProfileInfo of the protocol, without ok and error
        [[nodiscard]] nlohmann::json Info();
        /// Bytes of the finished capture `id` (0: the newest), at most maxBytes. An error's text, or empty.
        [[nodiscard]] std::string Read(std::uint32_t id, std::uint32_t offset, std::uint32_t maxBytes, std::vector<std::uint8_t> &data);

    private:
        /// Takes a finished recording and writes the capture
        void Collect();

        Diagnostics::ProfileRecorder &_recorder;
        Describe _describe;
        bool _ours = false; ///< the recorder runs for a client
        std::uint32_t _id = 0;
        std::string _capture; ///< the capture file's bytes
        std::uint32_t _frames = 0;
        std::string _endedBy;
        /// The step of every frame since the recording was asked for; none yet, or nullopt when they differ or were the clock's
        std::optional<double> _step;
        bool _steps = false;
        bool _oneStep = true;
    };
}

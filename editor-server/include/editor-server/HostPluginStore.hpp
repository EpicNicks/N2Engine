#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "editor-server/HostBuild.hpp"

namespace N2Engine::Editor
{
    /// Why a host changes no plugins, as one sentence without a full stop; empty for Open. The gate is decided as that of the
    /// builds (DecideHostBuildGate), with --allow-plugin-changes in the place of --allow-builds
    [[nodiscard]] std::string_view HostPluginStoreReason(HostBuildGate gate);

    /// What a client asks for (PluginStoreStart, since 1.53.0): a plugin's name and version, and nothing else. No address, no
    /// commit, no folder and no flag: where the plugin comes from is the host's to say.
    struct PluginStoreRequest
    {
        /// "installed", "available", "preview", "add" or "remove"
        std::string action;
        /// The plugin (preview, add and remove): letters, digits, '-' and '_', at most 64
        std::string name;
        /// The version (preview, where empty means the newest, and add)
        std::string version;
    };

    /**
     * Runs `n2build plugins` for the editor of a remote host (issue #614, docs/logging-and-editor.html#host-plugin-changes): one run at
     * a time, on a thread of its own. Only a host started with --allow-plugin-changes makes one. It builds and loads nothing.
     *
     * An add is only for what the last preview showed the same user, and the commit and the folder n2build is held to are the
     * ones that preview reported here, never a client's. n2build leaves project.n2proj alone (--keep-project-file): the host holds
     * that file in memory and takes each finished change into it (TakeChanges). A change that is cut off, by Cancel or by the
     * host's end, is one that n2build knows of and repairs: the plugin is added again, or removed.
     */
    class HostPluginStore
    {
    public:
        struct Config
        {
            /// The program that runs the script: Node
            std::filesystem::path program;
            /// Arguments before n2build's own: the script (tests put a shell's `-c` and its text here)
            std::vector<std::string> prefix;
            std::filesystem::path projectRoot;
        };

        /// An add or remove that worked, for the host to take into the project it holds in memory
        struct Change
        {
            std::string name;
            bool removed = false;
        };

        static constexpr std::chrono::seconds MaxEndWait{5};
        /// All the time a run has, its downloads included
        static constexpr std::chrono::minutes MaxRun{10};
        /// The most of n2build's result that a client is sent
        static constexpr std::size_t MaxResultBytes = 1024 * 1024;

        explicit HostPluginStore(Config config);
        ~HostPluginStore();
        HostPluginStore(const HostPluginStore &) = delete;
        HostPluginStore &operator=(const HostPluginStore &) = delete;

        /// Starts a run for `user`; empty when it started, else why not
        [[nodiscard]] std::string Start(const PluginStoreRequest &request, const std::string &user);
        /// Ends what runs
        void Cancel();
        /// An add or remove is running
        [[nodiscard]] bool Changing() const;
        /// The finished changes the host has not taken yet, oldest first
        [[nodiscard]] std::vector<Change> TakeChanges();
        /// The host ends: gives a running change MaxEndWait, then ends whatever still runs
        void Finish();

        /// PluginStoreState: id, status ("idle", "running", "succeeded", "failed" or "cancelled"), action, name, version, error,
        /// and result (n2build's, as ForClient leaves it)
        [[nodiscard]] nlohmann::json State() const;

        /// Why the request would not be run, empty when it is fine
        [[nodiscard]] static std::string Validate(const PluginStoreRequest &request);

        /// The project's keys with the change in build.plugins, or nothing when they say so already
        [[nodiscard]] static std::optional<nlohmann::json> WithPlugin(const nlohmann::json &keys, const Change &change);
        /// The text without what is this machine's business: paths, and addresses of repositories that are not https or have a
        /// user name in them
        [[nodiscard]] static std::string ForClient(std::string_view text, std::string_view projectRoot);

    private:
        /// What the last preview showed, and to whom
        struct Preview
        {
            std::string user;
            std::string name;
            std::string version;
            std::string commit;
            std::string folder;
        };

        [[nodiscard]] std::vector<std::string> Arguments(const PluginStoreRequest &request) const;
        void Run(std::shared_ptr<ProcessTree> process);
        [[nodiscard]] std::string Root() const;
        [[nodiscard]] static bool Changes(std::string_view action) { return action == "add" || action == "remove"; }

        Config _config;
        mutable std::mutex _mutex;
        uint32_t _id = 0;
        std::string _status = "idle";
        PluginStoreRequest _request;
        std::string _user;
        std::string _error;
        nlohmann::json _result;
        std::optional<Preview> _preview;
        std::vector<Change> _changes;
        bool _cancelRequested = false;
        std::shared_ptr<ProcessTree> _process;
        std::thread _worker;
    };
}

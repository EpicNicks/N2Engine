#include "editor-server/HostPluginStore.hpp"

#include <algorithm>
#include <format>
#include <system_error>
#include <utility>

#include "editor-server/EditorServer.hpp"
#include "editor-server/ServerLog.hpp"

namespace N2Engine::Editor
{
    namespace
    {
        constexpr std::size_t MaxNameBytes = 64;

        bool IsLetterOrDigit(const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        }

        bool IsPluginName(const std::string_view text)
        {
            return !text.empty() && text.size() <= MaxNameBytes && text.front() != '-' &&
                   std::ranges::all_of(text, [](const char c) { return IsLetterOrDigit(c) || c == '-' || c == '_'; });
        }

        /// It can't start as an option does: it is one argument of n2build's
        bool IsPluginVersion(const std::string_view text)
        {
            return !text.empty() && text.size() <= MaxNameBytes && IsLetterOrDigit(text.front()) &&
                   std::ranges::all_of(text, [](const char c)
                                       { return IsLetterOrDigit(c) || c == '-' || c == '_' || c == '.' || c == '+'; });
        }

        std::string Text(const nlohmann::json &object, const char *key)
        {
            const auto found = object.find(key);
            return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
        }

        std::string Who(const std::string &user) { return user.empty() ? "the client" : EditorServer::SanitizeForLog(user, 80); }
    }

    std::string_view HostPluginStoreReason(const HostBuildGate gate)
    {
        switch (gate)
        {
        case HostBuildGate::ReadOnly:
            return "The host is read-only: it changes no project";
        case HostBuildGate::NotAllowed:
            return "The host was started without --allow-plugin-changes: whoever runs it decides whether the project's native plugins may be changed from here";
        case HostBuildGate::NoProject:
            return "The host has no project";
        case HostBuildGate::NoTooling:
            return "The host found no Node or n2build to add plugins with";
        case HostBuildGate::Open:
            break;
        }
        return {};
    }

    std::optional<nlohmann::json> HostPluginStore::WithPlugin(const nlohmann::json &keys, const Change &change)
    {
        nlohmann::json changed = keys;
        nlohmann::json &build = changed["build"];
        if (!build.is_object())
        {
            build = nlohmann::json::object();
        }
        nlohmann::json &names = build["plugins"];
        if (!names.is_array())
        {
            names = nlohmann::json::array();
        }
        const auto found = std::ranges::find(names, nlohmann::json(change.name));
        if ((found != names.end()) != change.removed)
        {
            return std::nullopt;
        }
        if (change.removed)
        {
            names.erase(found);
        }
        else
        {
            names.push_back(change.name);
        }
        return changed;
    }

    HostPluginStore::HostPluginStore(Config config) : _config(std::move(config)) {}

    HostPluginStore::~HostPluginStore()
    {
        Finish();
        if (_worker.joinable())
        {
            _worker.join();
        }
    }

    void HostPluginStore::Finish()
    {
        const auto deadline = std::chrono::steady_clock::now() + MaxEndWait;
        while (Changing() && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        const std::lock_guard lock(_mutex);
        if (_process)
        {
            _cancelRequested = true;
            _process->Terminate();
        }
    }

    std::string HostPluginStore::Validate(const PluginStoreRequest &request)
    {
        const std::string &action = request.action;
        if (action == "installed" || action == "available")
        {
            return request.name.empty() && request.version.empty() ? "" : "This action names no plugin";
        }
        if (action != "preview" && action != "add" && action != "remove")
        {
            return "The action must be installed, available, preview, add or remove";
        }
        if (!IsPluginName(request.name))
        {
            return "A plugin is given by its name: 1 to 64 letters, digits, '-' and '_', not starting with '-'";
        }
        if (action == "remove" && !request.version.empty())
        {
            return "A plugin is removed by its name alone";
        }
        if (action != "remove" && !IsPluginVersion(request.version) && !(action == "preview" && request.version.empty()))
        {
            return "The version must be 1 to 64 letters, digits, '.', '-', '_' and '+', starting with a letter or digit";
        }
        return {};
    }

    std::vector<std::string> HostPluginStore::Arguments(const PluginStoreRequest &request) const
    {
        std::vector<std::string> all = _config.prefix;
        all.emplace_back("plugins");
        const auto add = [&all](auto &&...values) { (all.emplace_back(std::forward<decltype(values)>(values)), ...); };
        if (request.action == "installed" || request.action == "available")
        {
            add("list");
        }
        else if (request.action == "remove")
        {
            add("remove", request.name);
        }
        else
        {
            add("add", request.name);
        }
        add("--project", Root(), "--json");
        if (Changes(request.action))
        {
            add("--keep-project-file");
        }
        if (request.action == "available")
        {
            add("--available");
        }
        if (request.action == "preview" || request.action == "add")
        {
            // Both: a preview says already that a plugin from elsewhere is not replaced
            add("--same-source");
            if (!request.version.empty())
            {
                add("--version", request.version);
            }
        }
        if (request.action == "preview")
        {
            add("--dry-run");
        }
        if (request.action == "add")
        {
            // With '=': an empty folder is the whole repository, and no argument of its own can be lost on the way
            add("--expect-commit=" + _preview->commit, "--expect-folder=" + _preview->folder);
        }
        return all;
    }

    std::string HostPluginStore::Start(const PluginStoreRequest &request, const std::string &user)
    {
        if (std::string invalid = Validate(request); !invalid.empty())
        {
            return invalid;
        }
        std::thread finished;
        {
            const std::lock_guard lock(_mutex);
            if (_status == "running")
            {
                return "The host is busy with another request about plugins";
            }
            finished = std::move(_worker);
        }
        // Its last act was to set the status under the lock
        if (finished.joinable())
        {
            finished.join();
        }

        const std::lock_guard lock(_mutex);
        if (request.action == "add" && (!_preview || _preview->user != user || _preview->name != request.name ||
                                        _preview->version != request.version))
        {
            return "Look at this version first: a plugin is added only as it was last shown to you";
        }
        std::string error;
        std::shared_ptr<ProcessTree> process = ProcessTree::Start(_config.program, Arguments(request), error);
        if (!process)
        {
            return error;
        }
        ++_id;
        _status = "running";
        _request = request;
        _user = user;
        _error.clear();
        _result = nullptr;
        _cancelRequested = false;
        if (request.action == "preview" || Changes(request.action))
        {
            _preview.reset();
        }
        if (Changes(request.action))
        {
            ServerLog::Info(std::format("audit: plugin {}: user={} plugin={}{}", request.action, Who(user), request.name,
                                        request.version.empty() ? "" : " version=" + request.version));
        }
        _process = process;
        try
        {
            _worker = std::thread([this, process] { Run(process); });
        }
        catch (const std::system_error &)
        {
            process->Terminate();
            _process.reset();
            _status = "failed";
            _error = "The host could not start another thread";
            return _error;
        }
        return {};
    }

    void HostPluginStore::Run(const std::shared_ptr<ProcessTree> process)
    {
        constexpr std::size_t MaxOutput = 4 * 1024 * 1024;
        const auto deadline = std::chrono::steady_clock::now() + MaxRun;
        std::string output;
        bool timedOut = false;
        for (bool more = true; more;)
        {
            std::string chunk;
            more = process->Read(chunk, std::chrono::milliseconds(200));
            if (output.size() < MaxOutput)
            {
                output += chunk;
            }
            if (more && !timedOut && std::chrono::steady_clock::now() >= deadline)
            {
                timedOut = true;
                process->Terminate();
            }
        }
        const int exitCode = process->Wait();

        // n2build's last line is its result
        nlohmann::json result;
        for (std::size_t at = 0; at < output.size();)
        {
            const std::size_t end = std::min(output.find('\n', at), output.size());
            nlohmann::json line = nlohmann::json::parse(output.begin() + static_cast<std::ptrdiff_t>(at),
                                                        output.begin() + static_cast<std::ptrdiff_t>(end), nullptr, false);
            if (line.is_object() && Text(line, "type") == "result")
            {
                result = std::move(line);
            }
            at = end + 1;
        }
        const auto okay = result.is_object() ? result.find("ok") : result.end();
        const bool worked = exitCode == 0 && result.is_object() && okay != result.end() && okay->is_boolean() && okay->get<bool>();

        const std::lock_guard lock(_mutex);
        _process.reset();
        if (worked)
        {
            if (_request.action == "preview")
            {
                // The client names the version it was shown, which an empty request left to the repository
                _preview = Preview{_user, _request.name, Text(result, "version"), Text(result, "commit"), Text(result, "folder")};
            }
            if (Changes(_request.action))
            {
                _changes.push_back({_request.name, _request.action == "remove"});
                const std::string commit = Text(result, "commit");
                ServerLog::Info(std::format("audit: plugin {} done: user={} plugin={}{}{}", _request.action, Who(_user),
                                            _request.name, _request.version.empty() ? "" : " version=" + _request.version,
                                            commit.empty() ? "" : " commit=" + EditorServer::SanitizeForLog(commit, 80)));
            }
            const std::string root = Root();
            const auto clean = [&root](auto &&self, nlohmann::json &value) -> void
            {
                if (value.is_string())
                {
                    value = ForClient(value.get_ref<const std::string &>(), root);
                }
                else if (value.is_structured())
                {
                    for (auto &entry : value)
                    {
                        self(self, entry);
                    }
                }
            };
            clean(clean, result);
            const bool fits = result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).size() <= MaxResultBytes;
            _status = "succeeded";
            if (fits)
            {
                _result = std::move(result);
            }
            else
            {
                _result = {{"ok", true}, {"tooLong", true}};
            }
            return;
        }
        _status = _cancelRequested ? "cancelled" : "failed";
        if (!_cancelRequested)
        {
            _error = timedOut             ? "n2build did not finish in time"
                     : result.is_object() ? ForClient(Text(result, "error"), Root())
                                          : std::string{};
            if (_error.empty())
            {
                _error = std::format("n2build exited with code {} and did not say why", exitCode);
            }
        }
        if (Changes(_request.action))
        {
            ServerLog::Warn(std::format("audit: plugin {} {}: user={} plugin={}: {}", _request.action, _status, Who(_user),
                                        _request.name, EditorServer::SanitizeForLog(_error, 300)));
        }
    }

    std::string HostPluginStore::Root() const
    {
        const auto utf8 = _config.projectRoot.u8string();
        return {utf8.begin(), utf8.end()};
    }

    std::string HostPluginStore::ForClient(const std::string_view text, const std::string_view projectRoot)
    {
        std::string rest(text);
        for (std::size_t at = 0; !projectRoot.empty() && (at = rest.find(projectRoot, at)) != std::string::npos;)
        {
            rest.replace(at, projectRoot.size(), "<project>");
        }
        constexpr std::string_view Between = " \t\r\n'\"`(),;";
        std::string shown;
        for (std::size_t at = 0; at < rest.size();)
        {
            const std::size_t start = std::min(rest.find_first_not_of(Between, at), rest.size());
            const std::size_t end = std::min(rest.find_first_of(Between, start), rest.size());
            shown.append(rest, at, start - at);
            const std::string_view word = std::string_view(rest).substr(start, end - start);
            constexpr std::string_view Https = "https://";
            const bool https = word.starts_with(Https);
            const std::string_view host = https ? word.substr(Https.size(), word.substr(Https.size()).find('/')) : std::string_view{};
            const bool address = word.starts_with("git@") || word.find("://") != std::string_view::npos;
            if (address && (!https || host.find('@') != std::string_view::npos))
            {
                shown += "another repository";
            }
            else if (!https && ((word.size() > 1 && word.front() == '/') || word.find('\\') != std::string_view::npos ||
                                (word.size() > 2 && word[1] == ':' && word[2] == '/')))
            {
                shown += "a path of the host";
            }
            else
            {
                shown += word;
            }
            at = end;
        }
        return shown;
    }

    void HostPluginStore::Cancel()
    {
        const std::lock_guard lock(_mutex);
        if (_status == "running" && _process)
        {
            _cancelRequested = true;
            _process->Terminate();
        }
    }

    bool HostPluginStore::Changing() const
    {
        const std::lock_guard lock(_mutex);
        return _status == "running" && Changes(_request.action);
    }

    std::vector<HostPluginStore::Change> HostPluginStore::TakeChanges()
    {
        const std::lock_guard lock(_mutex);
        return std::exchange(_changes, {});
    }

    nlohmann::json HostPluginStore::State() const
    {
        const std::lock_guard lock(_mutex);
        nlohmann::json state{{"id", _id}, {"status", _status}, {"action", _request.action}, {"name", _request.name},
                             {"version", _request.version}};
        if (!_error.empty())
        {
            state["error"] = _error;
        }
        if (_result.is_object())
        {
            state["result"] = _result;
        }
        return state;
    }
}

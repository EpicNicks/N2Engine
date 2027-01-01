#include "engine/scripting/bindings/LuaBindings.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/Application.hpp"
#include "engine/Logger.hpp"
#include "engine/io/LatePacks.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/Vfs.hpp"
#include "engine/network/ReplicationCodec.hpp"
#include "engine/platform/Languages.hpp"
#include "engine/platform/PlatformHost.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        constexpr std::size_t kMostClipboardBytes = 1024 * 1024;
        constexpr const char *kNoFocus = "the game does not have the focus";

        /// Null without the focus: a clipboard can hold a password, and a game in the background has no reason to look
        Platform::IPlatformHost *ClipboardHost()
        {
            Platform::IPlatformHost *const host = Application::GetInstance().GetWindow().GetPlatformHost();
            return host != nullptr && host->IsFocused() ? host : nullptr;
        }
    }

    void BindApplication(LuaRuntime& runtime)
    {
        auto& lua = runtime.GetState();
        
        // ===== Assets: what a game asks before it loads a file that may come later (#425, LatePacks) =====
        lua["Assets"] = lua.create_table_with(
            // Whether the res:// file is there to load now: false while it is in a late pack that has not arrived (a web
            // package's build.web.lateAssets) or when it does not exist at all
            "IsAvailable", [](const std::string &path) -> bool
            {
                const std::filesystem::path resolved = IO::ResourceLoader::Instance().Resolve(IO::ResourcePath(path));
                return !IO::LatePacks::IsPending(resolved) && IO::Vfs::Instance().Exists(resolved);
            },
            // How many late packs have not arrived yet (0 outside the web player, and once all have)
            "PendingCount", []() -> int { return static_cast<int>(IO::LatePacks::Pending().size()); },
            // How many of them could not be fetched (the loader tried three times): their files will not come in this session
            "FailedCount", []() -> int { return static_cast<int>(IO::LatePacks::Failed().size()); });

        // ===== Application Global =====
        lua["Application"] = lua.create_table_with(
            // Refused on the editor host that edits (Application::SetScriptQuitAllowed), and whenever the process does not
            // run scripts (LuaExecutionPolicy::DeclarationsOnly). No script can reach this there, since nothing runs: it is
            // the guard for a path that is added later.
            "Quit", []()
            {
                if (!LuaRuntime::RunsScripts())
                {
                    Logger::Warn("Application.Quit is refused: this host does not run scripts");
                    return;
                }
                Application::QuitFromScript();
            },
            
            // Android before Linux and iOS before macOS: their compilers also define __linux__ and __APPLE__
            "GetPlatform", []() -> std::string {
#ifdef _WIN32
                return "Windows";
#elif defined(__ANDROID__)
                return "Android";
#elif defined(N2ENGINE_PLATFORM_IOS)
                return "iOS";
#elif __APPLE__
                return "macOS";
#elif __linux__
                return "Linux";
#else
                return "Unknown";
#endif
            },
            
            "GetCamera", []() -> Camera* {
                return Application::GetInstance().GetMainCamera();
            },

            // Whether the player's input goes to the game; OnApplicationFocus(focused) says when it changes
            "IsFocused", []() -> bool { return Application::GetInstance().IsFocused(); },

            // What the system draws over at each edge: left, top, right, bottom in window pixels; OnSafeAreaChanged says when
            // it changes
            "GetSafeAreaInsets", []() -> std::tuple<int, int, int, int>
            {
                const Platform::SafeAreaInsets insets = Application::GetInstance().GetSafeAreaInsets();
                return {insets.left, insets.top, insets.right, insets.bottom};
            },

            // BCP 47 tags in the player's order; empty when the platform says nothing
            "GetPreferredLanguages", []() -> sol::as_table_t<std::vector<std::string>>
            {
                const Platform::IPlatformHost *const host = Application::GetInstance().GetWindow().GetPlatformHost();
                return sol::as_table(host != nullptr ? host->PreferredLanguages() : Platform::SystemLanguages());
            },

            // Frames a second at most, for this run; 0 or nil: no maximum. PlayerConfig.SetMaxFrameRate also saves it.
            "SetMaxFrameRate", [](const sol::optional<int> rate) { Application::GetInstance().SetMaxFrameRate(rate.value_or(0)); },
            "GetMaxFrameRate", []() -> int { return Application::GetInstance().GetMaxFrameRate(); }
        );

        // ===== Clipboard Global: text only, and only while the game has the focus (docs/scripting-lua.html#clipboard) =====
        lua["Clipboard"] = lua.create_table_with(
            // The text, or nil and why there is none
            "GetText", []() -> std::tuple<sol::optional<std::string>, sol::optional<std::string>>
            {
                const Platform::IPlatformHost *const host = ClipboardHost();
                if (host == nullptr)
                {
                    return {sol::nullopt, std::string(kNoFocus)};
                }
                std::optional<std::string> text = host->ClipboardText();
                if (!text)
                {
                    return {sol::nullopt, std::string("the clipboard holds no text, or this platform has none")};
                }
                if (text->size() > kMostClipboardBytes)
                {
                    return {sol::nullopt, std::format("the text is longer than {} bytes", kMostClipboardBytes)};
                }
                return {std::move(*text), sol::nullopt};
            },
            // Whether it was set, or false and why not
            "SetText", [](const std::string &text) -> std::tuple<bool, sol::optional<std::string>>
            {
                if (text.size() > kMostClipboardBytes)
                {
                    return {false, std::format("the text is longer than {} bytes", kMostClipboardBytes)};
                }
                if (text.find('\0') != std::string::npos || !Network::IsValidUtf8(text))
                {
                    return {false, std::string("the text is not UTF-8, or has a zero byte")};
                }
                Platform::IPlatformHost *const host = ClipboardHost();
                if (host == nullptr)
                {
                    return {false, std::string(kNoFocus)};
                }
                if (!host->SetClipboardText(text))
                {
                    return {false, std::string("this platform has no clipboard, or it refused")};
                }
                return {true, sol::nullopt};
            });
    }
}
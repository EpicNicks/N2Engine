#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The player's preferred languages (issue #654; docs/platform.html#languages)
namespace N2Engine::Platform
{
    /// What the operating system says, in the user's order, as BCP 47 tags: Windows, Linux, macOS and iOS. Empty when it says
    /// nothing, and on the web and Android, whose players ask the page and the activity.
    [[nodiscard]] std::vector<std::string> SystemLanguages();

    /// The tags a game gets from what a platform reports: '_' becomes '-', an extension and what follows it is cut off
    /// ("en-US-u-hc-h12" is "en-US"), and what is no language tag ("", "und", "C") or came before is left out
    [[nodiscard]] std::vector<std::string> TidyLanguages(std::span<const std::string> reported);

    /// The languages of Linux's environment variables (null: not set). LANGUAGE is a list in order of preference; the locale is
    /// the first of LC_ALL, LC_MESSAGES and LANG that is set. As for gettext, LANGUAGE counts only with a locale other than C.
    [[nodiscard]] std::vector<std::string> LanguagesFromEnvironment(const char *language, const char *lcAll, const char *lcMessages,
                                                                    const char *lang);
}

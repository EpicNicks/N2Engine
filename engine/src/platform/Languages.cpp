#include "engine/platform/Languages.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace N2Engine::Platform
{
    namespace
    {
        // Not <cctype>'s: those ask the C locale
        bool IsLetter(const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        }

        bool IsLetterOrDigit(const char c)
        {
            return IsLetter(c) || (c >= '0' && c <= '9');
        }

        /// The tag without its extensions, or "" when it is none
        std::string Tidy(std::string tag)
        {
            std::ranges::replace(tag, '_', '-');
            std::size_t kept = 0;
            for (std::size_t begin = 0; begin <= tag.size();)
            {
                const std::size_t end = std::min(tag.find('-', begin), tag.size());
                const std::string_view part = std::string_view(tag).substr(begin, end - begin);
                if (begin == 0)
                {
                    // The language: two or three letters (ISO 639), or up to eight registered ones. Not a lone "C" or "x".
                    if (part.size() < 2 || part.size() > 8 || !std::ranges::all_of(part, IsLetter))
                    {
                        return {};
                    }
                }
                else if (part.size() == 1)
                {
                    break; // an extension's letter
                }
                else if (part.empty() || part.size() > 8 || !std::ranges::all_of(part, IsLetterOrDigit))
                {
                    return {};
                }
                kept = end;
                begin = end + 1;
            }
            tag.resize(kept);
            const std::string_view language = std::string_view(tag).substr(0, tag.find('-'));
            return language == "und" || language == "POSIX" ? std::string() : tag;
        }

        /// "zh_TW.UTF-8", "sr_RS@latin", "ca_ES@valencia" as a tag; "" for C and POSIX
        std::string FromLocaleName(std::string_view name)
        {
            std::string_view modifier;
            if (const std::size_t at = name.find('@'); at != std::string_view::npos)
            {
                modifier = name.substr(at + 1);
                name = name.substr(0, at);
            }
            name = name.substr(0, name.find('.'));
            std::string tag = Tidy(std::string(name));
            if (tag.empty())
            {
                return tag;
            }
            // The modifiers that say something of the language; "@euro" does not
            if (modifier == "latin" || modifier == "cyrillic" || modifier == "devanagari")
            {
                const char *const script = modifier == "latin" ? "-Latn" : modifier == "cyrillic" ? "-Cyrl" : "-Deva";
                tag.insert(std::min(tag.find('-'), tag.size()), script);
            }
            else if (modifier == "valencia")
            {
                tag += "-valencia";
            }
            return tag;
        }
    }

    std::vector<std::string> TidyLanguages(const std::span<const std::string> reported)
    {
        std::vector<std::string> tags;
        for (const std::string &text : reported)
        {
            if (std::string tag = Tidy(text); !tag.empty() && std::ranges::find(tags, tag) == tags.end())
            {
                tags.push_back(std::move(tag));
            }
        }
        return tags;
    }

    std::vector<std::string> LanguagesFromEnvironment(const char *const language, const char *const lcAll,
                                                      const char *const lcMessages, const char *const lang)
    {
        std::string locale;
        for (const char *const variable : {lcAll, lcMessages, lang})
        {
            if (variable != nullptr && *variable != '\0')
            {
                locale = FromLocaleName(variable);
                break;
            }
        }
        if (locale.empty())
        {
            return {};
        }
        std::vector<std::string> reported;
        std::string_view list = language != nullptr ? language : "";
        while (!list.empty())
        {
            const std::size_t end = std::min(list.find(':'), list.size());
            reported.push_back(FromLocaleName(list.substr(0, end)));
            list.remove_prefix(std::min(end + 1, list.size()));
        }
        reported.push_back(std::move(locale));
        return TidyLanguages(reported);
    }

    std::vector<std::string> SystemLanguages()
    {
        std::vector<std::string> reported;
#if defined(_WIN32)
        ULONG count = 0;
        ULONG length = 0;
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length) == 0 || length == 0)
        {
            return {};
        }
        // Names that end in a zero each, and one more zero after the last
        std::vector<wchar_t> names(length);
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &length) == 0)
        {
            return {};
        }
        std::string name;
        for (const wchar_t c : names)
        {
            if (c != L'\0')
            {
                name += c < 0x80 ? static_cast<char>(c) : '?'; // a tag is ASCII; anything else makes it none
            }
            else if (!name.empty())
            {
                reported.push_back(std::exchange(name, {}));
            }
        }
#elif defined(__APPLE__)
        // What NSLocale.preferredLanguages returns, without Objective-C
        if (const CFArrayRef languages = CFLocaleCopyPreferredLanguages(); languages != nullptr)
        {
            for (CFIndex i = 0; i < CFArrayGetCount(languages); ++i)
            {
                char tag[128];
                if (CFStringGetCString(static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages, i)), tag, sizeof(tag),
                                       kCFStringEncodingUTF8))
                {
                    reported.emplace_back(tag);
                }
            }
            CFRelease(languages);
        }
#elif defined(__linux__) && !defined(__ANDROID__)
        return LanguagesFromEnvironment(std::getenv("LANGUAGE"), std::getenv("LC_ALL"), std::getenv("LC_MESSAGES"),
                                        std::getenv("LANG"));
#endif
        return TidyLanguages(reported);
    }
}

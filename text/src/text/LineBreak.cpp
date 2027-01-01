#include "LineBreak.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace N2Engine::Text::Detail
{
    namespace
    {
        struct Range
        {
            char32_t first;
            char32_t last;
        };

        template <std::size_t N>
        bool IsIn(const Range (&ranges)[N], const char32_t c)
        {
            return std::ranges::any_of(ranges, [c](const Range &range) { return c >= range.first && c <= range.last; });
        }

        // Written as numbers: the compilers don't all read a source file as UTF-8

        // Han, kana, bopomofo and the punctuation and full-width forms used with them. Hangul is tested before these.
        constexpr Range kWide[] = {
            {0x2E80, 0x2FFF},   // radicals, description characters
            {0x3001, 0x312F},   // CJK punctuation, hiragana, katakana, bopomofo
            {0x3190, 0x4DBF},   // annotations, bopomofo and katakana extensions, enclosed and squared forms, Han extension A
            {0x4E00, 0x9FFF},   // Han
            {0xF900, 0xFAFF},   // Han compatibility forms
            {0xFF01, 0xFF9F},   // full-width ASCII and punctuation, half-width katakana
            {0xFFE0, 0xFFE6},   // full-width signs
            {0x1B000, 0x1B16F}, // kana supplement and extensions
            {0x20000, 0x3FFFD}, // Han extensions B and later
        };

        constexpr Range kHangul[] = {
            {0x1100, 0x11FF}, {0x3130, 0x318F}, {0xA960, 0xA97F}, {0xAC00, 0xD7FF}, {0xFFA0, 0xFFDC},
        };

        constexpr Range kCombining[] = {
            {0x0300, 0x036F}, {0x200D, 0x200D}, {0x20D0, 0x20FF}, {0x302A, 0x302D}, {0x3099, 0x309A},
            {0xFE00, 0xFE0F}, {0xFE20, 0xFE2F}, {0xFF9E, 0xFF9F}, {0xE0100, 0xE01EF},
        };

        // No line starts with these
        constexpr std::u32string_view kNotAtStart =
            // closing brackets and quotes
            U")]}\u00BB\u2019\u201D\u203A\u3009\u300B\u300D\u300F\u3011\u3015\u3017\u3019\u301B\u301E\u301F\uFF09\uFF3D\uFF5D\uFF60\uFF63"
            // stops, commas, colons, exclamation and question marks
            U"!,.:;?\u203C\u2047\u2048\u2049\u3001\u3002\uFF01\uFF0C\uFF0E\uFF1A\uFF1B\uFF1F\uFF61\uFF64"
            // middle dots, ellipses, dashes, hyphens and the slash
            U"\u00B7\u2025\u2026\u2027\u30FB\uFF65-/\u2010\u2013\u301C\u30A0\uFF5E"
            // iteration marks, voicing marks and the long vowel mark
            U"\u3005\u303B\u309B\u309C\u309D\u309E\u30FC\u30FD\u30FE\uFF70"
            // small kana
            U"\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308E\u3095\u3096"
            U"\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7\u30EE\u30F5\u30F6"
            U"\uFF67\uFF68\uFF69\uFF6A\uFF6B\uFF6C\uFF6D\uFF6E\uFF6F"
            // units after a number
            U"%\u00A2\u00B0\u2030\u2032\u2033\u2103\u2109\uFF05\uFFE0";

        constexpr Range kSmallKatakanaExtensions = {0x31F0, 0x31FF};

        // No line ends with these
        constexpr std::u32string_view kNotAtEnd =
            // opening brackets and quotes
            U"([{\u00AB\u2018\u201C\u2039\u3008\u300A\u300C\u300E\u3010\u3014\u3016\u3018\u301A\u301D\uFF08\uFF3B\uFF5B\uFF5F\uFF62"
            // signs before a number
            U"$\u00A3\u00A5\u20A9\u20AC\u2116\uFF04\uFFE1\uFFE5\uFFE6";

        // Straight quotes may open or close, and the others are there to hold their neighbours together
        constexpr std::u32string_view kGlue = U"\"'\u00A0\u202F\u2060\uFEFF";

        bool Has(const std::u32string_view set, const char32_t c)
        {
            return set.find(c) != std::u32string_view::npos;
        }
    }

    bool IsCombining(const char32_t c)
    {
        return c >= 0x0300 && IsIn(kCombining, c);
    }

    bool CanBreakBetween(const char32_t before, const char32_t after)
    {
        // Every range above starts past this: most text ends here
        if (before < 0x1100 && after < 0x1100)
        {
            return false;
        }
        if (IsIn(kHangul, before) || IsIn(kHangul, after) || !(IsIn(kWide, before) || IsIn(kWide, after)))
        {
            return false;
        }
        const bool smallKana = after >= kSmallKatakanaExtensions.first && after <= kSmallKatakanaExtensions.last;
        return !smallKana && !IsCombining(after) && !Has(kNotAtStart, after) && !Has(kNotAtEnd, before) &&
               !Has(kGlue, before) && !Has(kGlue, after);
    }
}

#pragma once

namespace N2Engine::Text::Detail
{
    /// Whether a line may end between two neighbouring characters of Chinese or Japanese text, which has no spaces to
    /// break at: one of them is a Han character, kana or their punctuation, and neither forbids it (a closing mark or a
    /// small kana starts no line, an opening mark ends none). A small part of Unicode's line breaking rules (UAX #14).
    /// Always false between other characters, and beside Hangul: Korean breaks at its spaces.
    [[nodiscard]] bool CanBreakBetween(char32_t before, char32_t after);

    /// A character drawn on the one before it (an accent, a variation selector): it never leaves it, and what may
    /// follow is decided by that one
    [[nodiscard]] bool IsCombining(char32_t c);
}

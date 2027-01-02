#include "ComplexText.hpp"

#include <algorithm>

#ifdef N2ENGINE_TEXTSHAPING_ENABLED
#include <SheenBidi/SheenBidi.h>
#endif

namespace N2Engine::Text::Detail
{
#ifdef N2ENGINE_TEXTSHAPING_ENABLED
    bool IsComplex(const std::u32string_view text)
    {
        return std::ranges::any_of(text, [](const char32_t c)
        {
            if (c < 0x0590) // before the first right-to-left script: nearly every text
            {
                return false;
            }
            if (IsJoined(c) || IsDirectionControl(c))
            {
                return true;
            }
            const SBBidiType type = SBCodepointGetBidiType(c);
            return type == SBBidiTypeR || type == SBBidiTypeAL;
        });
    }

    bool IsRightToLeft(const std::u32string_view text)
    {
        int isolates = 0; // what is isolated has no say
        for (const char32_t c : text)
        {
            switch (SBCodepointGetBidiType(c))
            {
            case SBBidiTypeLRI:
            case SBBidiTypeRLI:
            case SBBidiTypeFSI:
                ++isolates;
                break;
            case SBBidiTypePDI:
                isolates = std::max(0, isolates - 1);
                break;
            case SBBidiTypeL:
                if (isolates == 0)
                {
                    return false;
                }
                break;
            case SBBidiTypeR:
            case SBBidiTypeAL:
                if (isolates == 0)
                {
                    return true;
                }
                break;
            default:
                break;
            }
        }
        return false;
    }

    std::vector<std::uint8_t> DirectionLevels(const std::u32string_view paragraph, const bool rightToLeft)
    {
        std::vector<std::uint8_t> levels(paragraph.size(), rightToLeft ? 1 : 0);
        const SBCodepointSequence sequence{SBStringEncodingUTF32, paragraph.data(), paragraph.size()};
        const SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
        if (algorithm == nullptr)
        {
            return levels; // empty, or no memory
        }
        // A character that ends a paragraph (U+2029) ends the algorithm's too, though not the layout's
        for (SBUInteger begin = 0; begin < paragraph.size();)
        {
            const SBParagraphRef part = SBAlgorithmCreateParagraph(algorithm, begin, paragraph.size() - begin, rightToLeft ? 1 : 0);
            if (part == nullptr)
            {
                break;
            }
            const SBUInteger length = SBParagraphGetLength(part);
            std::copy_n(SBParagraphGetLevelsPtr(part), length, levels.begin() + static_cast<std::ptrdiff_t>(begin));
            SBParagraphRelease(part);
            if (length == 0)
            {
                break;
            }
            begin += length;
        }
        SBAlgorithmRelease(algorithm);
        return levels;
    }

    char32_t Mirrored(const char32_t c)
    {
        const SBCodepoint mirror = SBCodepointGetMirror(c);
        return mirror != 0 ? static_cast<char32_t>(mirror) : c;
    }
#else
    bool IsComplex(std::u32string_view) { return false; }
    bool IsRightToLeft(std::u32string_view) { return false; }
    std::vector<std::uint8_t> DirectionLevels(const std::u32string_view paragraph, bool)
    {
        return std::vector<std::uint8_t>(paragraph.size(), 0);
    }
    char32_t Mirrored(const char32_t c) { return c; }
#endif
}

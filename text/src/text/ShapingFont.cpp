#include "ComplexText.hpp"

#include <algorithm>
#include <array>

#include "text/Shaper.hpp"

#ifdef N2ENGINE_TEXTSHAPING_ENABLED
#include <hb-ot.h>
#include <hb.h>
#endif

namespace N2Engine::Text
{
#ifdef N2ENGINE_TEXTSHAPING_ENABLED
    bool IsShapingInBuild()
    {
        return true;
    }

    namespace Detail
    {
        namespace
        {
            template <auto Destroy>
            struct Deleter
            {
                template <typename T>
                void operator()(T *object) const { Destroy(object); }
            };
            using Blob = std::unique_ptr<hb_blob_t, Deleter<hb_blob_destroy>>;
            using Face = std::unique_ptr<hb_face_t, Deleter<hb_face_destroy>>;
            using Font = std::unique_ptr<hb_font_t, Deleter<hb_font_destroy>>;
            using Buffer = std::unique_ptr<hb_buffer_t, Deleter<hb_buffer_destroy>>;
            using Set = std::unique_ptr<hb_set_t, Deleter<hb_set_destroy>>;

            /// Each character's cluster is its index in the text
            Buffer MakeBuffer(const std::u32string_view text, const std::size_t begin, const std::size_t end, const bool rightToLeft)
            {
                Buffer buffer(hb_buffer_create());
                static_assert(sizeof(char32_t) == sizeof(std::uint32_t));
                hb_buffer_add_codepoints(buffer.get(), reinterpret_cast<const hb_codepoint_t *>(text.data()), static_cast<int>(text.size()),
                                         static_cast<unsigned int>(begin), static_cast<int>(end - begin));
                hb_buffer_set_direction(buffer.get(), rightToLeft ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
                hb_buffer_set_script(buffer.get(), HB_SCRIPT_ARABIC);
                // Named, so that the machine's own language never decides how a text looks
                hb_buffer_set_language(buffer.get(), hb_language_from_string("und", -1));
                hb_buffer_set_flags(buffer.get(), HB_BUFFER_FLAG_REMOVE_DEFAULT_IGNORABLES);
                return buffer;
            }
        }

        struct ShapingFont::Impl
        {
            Font font;
        };

        ShapingFont::ShapingFont(const std::span<const std::byte> font) : _impl(std::make_unique<Impl>())
        {
            const Blob blob(hb_blob_create(reinterpret_cast<const char *>(font.data()), static_cast<unsigned int>(font.size()),
                                           HB_MEMORY_MODE_READONLY, nullptr, nullptr));
            const Face face(hb_face_create(blob.get(), 0));
            _impl->font.reset(hb_font_create(face.get()));
            hb_font_make_immutable(_impl->font.get());
        }

        ShapingFont::~ShapingFont() = default;

        std::vector<JoinedGlyph> ShapingFont::Shape(const std::u32string_view text, const std::size_t begin, const std::size_t end,
                                                    const bool rightToLeft) const
        {
            const Buffer buffer = MakeBuffer(text, begin, end, rightToLeft);
            hb_shape(_impl->font.get(), buffer.get(), nullptr, 0);
            if (rightToLeft) // it gives the glyphs from left to right
            {
                hb_buffer_reverse(buffer.get());
            }
            unsigned int count = 0;
            const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
            const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer.get(), &count);
            std::vector<JoinedGlyph> glyphs(count);
            for (unsigned int i = 0; i < count; ++i)
            {
                glyphs[i] = JoinedGlyph{infos[i].codepoint, infos[i].cluster, positions[i].x_advance, positions[i].x_offset,
                                        positions[i].y_offset, i == 0 || infos[i - 1].cluster != infos[i].cluster};
            }
            return glyphs;
        }

        void ShapingFont::AddForms(const std::span<const char32_t> characters, std::set<GlyphId> &glyphs) const
        {
            // What the font's rules can turn these characters into
            const std::u32string_view text(characters.data(), characters.size());
            const Buffer buffer = MakeBuffer(text, 0, text.size(), true);
            const Set closure(hb_set_create());
            hb_ot_shape_glyphs_closure(_impl->font.get(), buffer.get(), nullptr, 0, closure.get());
            for (hb_codepoint_t glyph = HB_SET_VALUE_INVALID; hb_set_next(closure.get(), &glyph);)
            {
                glyphs.insert(glyph);
            }
            // And for an old font without rules, whose joined forms are characters of their own: each letter in its four places
            constexpr char32_t kJoiner = 0x200D;
            const auto add = [&](const std::u32string_view sample)
            {
                for (const JoinedGlyph &glyph : Shape(sample, 0, sample.size(), true))
                {
                    glyphs.insert(glyph.glyph);
                }
            };
            for (const char32_t c : characters)
            {
                const std::array<char32_t, 3> sample{kJoiner, c, kJoiner};
                const std::u32string_view all(sample.data(), sample.size());
                add(all.substr(1, 1));
                add(all.substr(0, 2));
                add(all.substr(1, 2));
                add(all);
                if (c == 0x0622 || c == 0x0623 || c == 0x0625 || c == 0x0627) // lam and alef are one glyph
                {
                    const std::array<char32_t, 3> ligature{kJoiner, 0x0644, c};
                    add({ligature.data(), ligature.size()});
                    add({ligature.data() + 1, 2});
                }
            }
        }
    }
#else
    bool IsShapingInBuild()
    {
        return false;
    }

    namespace Detail
    {
        struct ShapingFont::Impl
        {
        };
        ShapingFont::ShapingFont(std::span<const std::byte>) {}
        ShapingFont::~ShapingFont() = default;
        std::vector<JoinedGlyph> ShapingFont::Shape(std::u32string_view, std::size_t, std::size_t, bool) const { return {}; }
        void ShapingFont::AddForms(std::span<const char32_t>, std::set<GlyphId> &) const {}
    }
#endif
}

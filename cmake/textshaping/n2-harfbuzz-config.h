/* What of HarfBuzz the engine builds (HB_CONFIG_OVERRIDE_H): shaping with a font's OpenType rules, and nothing that draws, edits
 * or describes a font. HB_LEAN is set beside this file's name (CMakeLists.txt, scripts/build-font-atlas-tool.sh). */
#define HB_NO_AAT
#define HB_NO_BEYOND_64K
#define HB_NO_COLOR
#define HB_NO_DRAW
#define HB_NO_PAINT
/* HB_NO_LEGACY, but for the joining of Arabic in old fonts, which have the joined letters and no rules for them */
#define HB_NO_CMAP_LEGACY_SUBTABLES
#define HB_NO_FALLBACK_SHAPE
#define HB_NO_OT_KERN
#define HB_NO_OT_LAYOUT_BLOCKLIST
#define HB_NO_OT_SHAPER_HEBREW_FALLBACK
#define HB_NO_OT_SHAPER_THAI_FALLBACK
#define HB_NO_OT_SHAPER_VOWEL_CONSTRAINTS
#define HB_NO_OT_SHAPER_MYANMAR_ZAWGYI

/*
 * libs/saturn-base/fonts — the shipped fonts. Each lives in its own
 * fonts/font_<name>.c; link only the ones you use. Licences: fonts/CREDITS.
 */

#ifndef SATURN_BASE_FONTS_H
#define SATURN_BASE_FONTS_H

#include <saturn_base/font.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const saturn_font_desc_t saturn_font_builtin_8x8;    /* MIT, has lowercase */
extern const saturn_font_desc_t saturn_font_spleen_5x8;     /* BSD-2-Clause */
extern const saturn_font_desc_t saturn_font_spleen_8x16;    /* BSD-2-Clause */
extern const saturn_font_desc_t saturn_font_alagard_16x16;  /* CC-BY 3.0 */
extern const saturn_font_desc_t saturn_font_buch_4x6;       /* CC0, uppercase only */
extern const saturn_font_desc_t saturn_font_buch_8x12;      /* CC0 */
extern const saturn_font_desc_t saturn_font_buch_16x24;     /* CC0, uppercase only */
extern const saturn_font_desc_t saturn_font_geebeeyay_8x8;  /* CC-BY 4.0 */
extern const saturn_font_desc_t saturn_font_bubblemad_8x8;  /* CC-BY 4.0 */
extern const saturn_font_desc_t saturn_font_kromasky_16x16; /* CC-BY 4.0 */

#define saturn_font_default saturn_font_builtin_8x8

#ifdef __cplusplus
}
#endif
#endif /* SATURN_BASE_FONTS_H */

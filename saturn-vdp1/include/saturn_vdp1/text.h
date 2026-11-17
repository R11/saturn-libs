/*
 * libs/saturn-vdp1/text.h — text as VDP1 glyph sprites at exact pixel
 * positions, in any font registered from saturn-base.
 *
 *   saturn_vdp1_init(320, 224);          after the PAL is installed
 *   saturn_vdp1_font_add(&saturn_font_default);
 *   ...begin_frame...
 *   saturn_vdp1_draw_text(13, 7, "Hello", saturn_vdp1_rgb(255, 255, 255));
 *   ...end_frame...
 */

#ifndef SATURN_VDP1_TEXT_H
#define SATURN_VDP1_TEXT_H

#include <stdint.h>
#include <saturn_base/result.h>
#include <saturn_base/font.h>
#include <saturn_vdp1.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Registers and uploads a font (outside a frame). Returns its index, or a
 * negative saturn_result_t. The first font added becomes active. */
int             saturn_vdp1_font_add   (const saturn_font_desc_t* font);
saturn_result_t saturn_vdp1_font_select(int index);
const saturn_font_desc_t* saturn_vdp1_font_active(void);
/* Forgets every font; call after re-initialising the PAL. */
void            saturn_vdp1_text_reset (void);
/* First texture byte not used by fonts, for app sprites. */
uint32_t        saturn_vdp1_text_tex_end(void);

/* Top-left of the first cell at (x, y); each character advances the pen by
 * the font's advance_x. Blank glyphs and characters outside the font cost no
 * command. NO_SPACE means the frame filled up part-way through. */
saturn_result_t saturn_vdp1_draw_text  (int16_t x, int16_t y, const char* text,
                                        saturn_vdp1_color_t color);
uint16_t        saturn_vdp1_text_width (const char* text);

#ifdef __cplusplus
}
#endif
#endif /* SATURN_VDP1_TEXT_H */

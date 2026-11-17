/*
 * libs/saturn-vdp1/core/saturn_vdp1_text.c — font upload and glyph-sprite
 * text over the core's prim list. See saturn_vdp1/text.h.
 */

#include <saturn_vdp1/text.h>

static saturn_font_registry_t g_reg;
static int                    g_reg_ready;

static void ensure_registry(void)
{
    if (!g_reg_ready) {
        saturn_font_registry_init(&g_reg);
        g_reg_ready = 1;
    }
}

void saturn_vdp1_text_reset(void)
{
    saturn_font_registry_init(&g_reg);
    g_reg_ready = 1;
}

int saturn_vdp1_font_add(const saturn_font_desc_t* font)
{
    uint8_t buf[SATURN_FONT_MAX_CELL * SATURN_FONT_MAX_CELL / 2];
    const saturn_font_entry_t* e;
    saturn_result_t r;
    int idx, g, prev_active;

    ensure_registry();
    if (saturn_font_validate(font) != 0) return SATURN_ERR_INVALID;

    prev_active = g_reg.active;
    idx = saturn_font_register(&g_reg, font);
    if (idx < 0) return SATURN_ERR_NO_SPACE;
    e = &g_reg.fonts[idx];

    for (g = 0; g < font->char_count; ++g) {
        uint32_t i;
        for (i = 0; i < e->char_4bpp_size; ++i) buf[i] = 0;
        saturn_font_glyph_to_4bpp(font, g, buf, 1);
        r = saturn_vdp1_upload(e->vram_offset + (uint32_t)g * e->char_4bpp_size,
                               buf, e->char_4bpp_size);
        if (r != SATURN_OK) {
            g_reg.count--;
            g_reg.vram_cursor = e->vram_offset;
            g_reg.active = prev_active;
            return r;
        }
    }
    return idx;
}

saturn_result_t saturn_vdp1_font_select(int index)
{
    ensure_registry();
    if (index < 0 || index >= g_reg.count) return SATURN_ERR_INVALID;
    saturn_font_set_active(&g_reg, index);
    return SATURN_OK;
}

const saturn_font_desc_t* saturn_vdp1_font_active(void)
{
    const saturn_font_entry_t* e;
    ensure_registry();
    e = saturn_font_get_active_entry(&g_reg);
    return e ? &e->desc : 0;
}

uint32_t saturn_vdp1_text_tex_end(void)
{
    ensure_registry();
    return (g_reg.vram_cursor + 7u) & ~7u;
}

saturn_result_t saturn_vdp1_draw_text(int16_t x, int16_t y, const char* text,
                                      saturn_vdp1_color_t color)
{
    const saturn_font_entry_t* e;
    const saturn_font_desc_t*  f;
    int16_t pen = x;

    ensure_registry();
    e = saturn_font_get_active_entry(&g_reg);
    if (!e)    return SATURN_ERR_NOT_READY;
    if (!text) return SATURN_ERR_INVALID;
    f = &e->desc;

    for (; *text; ++text, pen = (int16_t)(pen + f->advance_x)) {
        int g = saturn_font_index(f, (unsigned char)*text);
        saturn_result_t r;
        if (g < 0 || saturn_font_glyph_blank(f, g)) continue;
        r = saturn_vdp1_submit_glyph(pen, y, f->cell_width, f->cell_height,
                                     e->vram_offset + (uint32_t)g * e->char_4bpp_size,
                                     color);
        if (r != SATURN_OK) return r;
    }
    return SATURN_OK;
}

uint16_t saturn_vdp1_text_width(const char* text)
{
    const saturn_font_desc_t* f = saturn_vdp1_font_active();
    return (uint16_t)saturn_font_text_width(f, text);
}

/*
 * libs/saturn-base/font.c — font descriptor registry and 1bpp -> 4bpp
 * conversion. See saturn_base/font.h.
 */

#include <saturn_base/font.h>

#include <stddef.h>
#include <string.h>

void saturn_font_convert_row(uint8_t src_row, uint8_t* dst, uint8_t fg_index)
{
    int i;
    if (!dst) return;
    for (i = 0; i < 4; i++) {
        uint8_t hi = (uint8_t)((src_row >> (7 - i * 2)) & 1u ? fg_index : 0u);
        uint8_t lo = (uint8_t)((src_row >> (6 - i * 2)) & 1u ? fg_index : 0u);
        dst[i] = (uint8_t)((hi << 4) | (lo & 0x0Fu));
    }
}

void saturn_font_convert_row_wide(const uint8_t* src_row, uint8_t* dst,
                                  int bytes_per_row, uint8_t fg_index)
{
    int i;
    if (!src_row || !dst || bytes_per_row <= 0) return;
    for (i = 0; i < bytes_per_row; i++) {
        saturn_font_convert_row(src_row[i], &dst[i * 4], fg_index);
    }
}

int saturn_font_validate(const saturn_font_desc_t* f)
{
    if (!f || !f->data_1bpp)                        return -1;
    if (f->cell_width == 0 || f->cell_height == 0)  return -1;
    if (f->cell_width % 8 != 0)                     return -1;
    if (f->cell_width > SATURN_FONT_MAX_CELL)       return -1;
    if (f->cell_height > SATURN_FONT_MAX_CELL)      return -1;
    if (f->char_count == 0)                         return -1;
    if (f->bytes_per_row_1bpp != f->cell_width / 8) return -1;
    return 0;
}

int saturn_font_index(const saturn_font_desc_t* f, int ch)
{
    if (!f || ch < f->first_char || ch >= f->first_char + f->char_count) return -1;
    return ch - f->first_char;
}

static const uint8_t* glyph_bits(const saturn_font_desc_t* f, int index)
{
    return &f->data_1bpp[(size_t)index * f->cell_height * f->bytes_per_row_1bpp];
}

int saturn_font_glyph_blank(const saturn_font_desc_t* f, int index)
{
    const uint8_t* g;
    size_t i, n;
    if (!f || index < 0 || index >= f->char_count) return 1;
    g = glyph_bits(f, index);
    n = (size_t)f->cell_height * f->bytes_per_row_1bpp;
    for (i = 0; i < n; i++) {
        if (g[i]) return 0;
    }
    return 1;
}

int saturn_font_glyph_to_4bpp(const saturn_font_desc_t* f, int index,
                              uint8_t* dst, uint8_t fg_index)
{
    const uint8_t* g;
    int row, bpr;
    if (!f || !dst || index < 0 || index >= f->char_count) return -1;
    g   = glyph_bits(f, index);
    bpr = f->bytes_per_row_1bpp;
    for (row = 0; row < f->cell_height; row++) {
        saturn_font_convert_row_wide(&g[row * bpr], &dst[row * bpr * 4], bpr, fg_index);
    }
    return 0;
}

uint32_t saturn_font_text_width(const saturn_font_desc_t* f, const char* text)
{
    if (!f || !text) return 0;
    return (uint32_t)strlen(text) * f->advance_x;
}

void saturn_font_registry_init(saturn_font_registry_t* reg)
{
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
    reg->active = -1;
}

int saturn_font_register(saturn_font_registry_t* reg, const saturn_font_desc_t* desc)
{
    saturn_font_entry_t* e;
    uint32_t cursor;
    if (!reg || reg->count >= SATURN_FONT_MAX_FONTS) return -1;
    if (saturn_font_validate(desc) != 0)             return -1;

    e = &reg->fonts[reg->count];
    e->desc            = *desc;
    /* VDP1 texture addresses are in 8-byte units, so every glyph starts aligned. */
    e->char_4bpp_size  = (((uint32_t)desc->cell_width * desc->cell_height / 2u) + 7u) & ~7u;
    e->total_4bpp_size = (uint32_t)desc->char_count * e->char_4bpp_size;

    cursor             = (reg->vram_cursor + 7u) & ~7u;
    e->vram_offset     = cursor;
    reg->vram_cursor   = cursor + e->total_4bpp_size;

    if (reg->count++ == 0) reg->active = 0;
    return reg->count - 1;
}

void saturn_font_set_active(saturn_font_registry_t* reg, int index)
{
    if (!reg || index < 0 || index >= reg->count) return;
    reg->active = index;
}

const saturn_font_entry_t* saturn_font_get_active_entry(const saturn_font_registry_t* reg)
{
    if (!reg || reg->active < 0 || reg->active >= reg->count) return NULL;
    return &reg->fonts[reg->active];
}

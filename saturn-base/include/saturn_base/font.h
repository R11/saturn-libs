/*
 * libs/saturn-base/font — 1bpp bitmap font descriptors, a registry that
 * lays fonts out in a 4bpp texture area, and 1bpp -> 4bpp conversion.
 * Portable; the VDP1 text path in saturn-vdp1 consumes it.
 */

#ifndef SATURN_BASE_FONT_H
#define SATURN_BASE_FONT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SATURN_FONT_MAX_FONTS  12
#define SATURN_FONT_MAX_CELL   32

/* Glyph g, row r starts at data_1bpp[(g * cell_height + r) * bytes_per_row_1bpp];
 * MSB of each byte is the leftmost pixel. */
typedef struct saturn_font_desc {
    const char*    name;
    const uint8_t* data_1bpp;
    uint16_t cell_width;          /* multiple of 8 (VDP1 sprite width) */
    uint16_t cell_height;
    uint16_t advance_x;           /* pen advance; may be less than cell_width */
    uint16_t first_char;
    uint16_t char_count;
    uint16_t bytes_per_row_1bpp;  /* cell_width / 8 */
} saturn_font_desc_t;

typedef struct saturn_font_entry {
    saturn_font_desc_t desc;
    uint32_t vram_offset;         /* byte offset in the 4bpp texture area */
    uint32_t char_4bpp_size;      /* per-glyph stride, rounded up to 8 bytes */
    uint32_t total_4bpp_size;
} saturn_font_entry_t;

typedef struct saturn_font_registry {
    saturn_font_entry_t fonts[SATURN_FONT_MAX_FONTS];
    int      count;
    int      active;              /* -1 when empty */
    uint32_t vram_cursor;         /* next free byte, 8-byte aligned */
} saturn_font_registry_t;

/* 8 pixels -> 4 bytes of big-endian nibbles; set bits become fg_index. */
void saturn_font_convert_row(uint8_t src_row, uint8_t* dst, uint8_t fg_index);
void saturn_font_convert_row_wide(const uint8_t* src_row, uint8_t* dst,
                                  int bytes_per_row, uint8_t fg_index);
/* Whole glyph into dst (cell_width * cell_height / 2 bytes). Returns 0, or -1
 * if index is out of range. */
int  saturn_font_glyph_to_4bpp(const saturn_font_desc_t* f, int index,
                               uint8_t* dst, uint8_t fg_index);

int  saturn_font_validate(const saturn_font_desc_t* f);   /* 0 or -1 */
/* Glyph index for ch, or -1 when the font does not cover it. */
int  saturn_font_index(const saturn_font_desc_t* f, int ch);
int  saturn_font_glyph_blank(const saturn_font_desc_t* f, int index);
/* Sum of advances; equals the x of the pen after drawing text. */
uint32_t saturn_font_text_width(const saturn_font_desc_t* f, const char* text);

void saturn_font_registry_init(saturn_font_registry_t* reg);
/* Returns the new index, or -1 if full or the descriptor is invalid. The first
 * font registered becomes active. */
int  saturn_font_register(saturn_font_registry_t* reg, const saturn_font_desc_t* desc);
void saturn_font_set_active(saturn_font_registry_t* reg, int index);
const saturn_font_entry_t* saturn_font_get_active_entry(const saturn_font_registry_t* reg);

#ifdef __cplusplus
}
#endif
#endif /* SATURN_BASE_FONT_H */

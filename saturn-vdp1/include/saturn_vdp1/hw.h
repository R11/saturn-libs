/*
 * libs/saturn-vdp1/hw.h — VDP1 command-table encoding, shared by the
 * Saturn backends and the host model. VRAM is addressed as 16-bit words
 * so host and SH-2 lay out bytes identically.
 */

#ifndef SATURN_VDP1_HW_H
#define SATURN_VDP1_HW_H

#include <stdint.h>
#include <saturn_base/result.h>
#include <saturn_vdp1.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SATURN_VDP1_HW_VRAM_BYTES    0x80000u
#define SATURN_VDP1_HW_CMD_BYTES     32u
#define SATURN_VDP1_HW_LUT_BYTES     32u

#define SATURN_VDP1_HW_CMD_SPRITE    0x0000u
#define SATURN_VDP1_HW_CMD_POLYGON   0x0004u
#define SATURN_VDP1_HW_CMD_SYSCLIP   0x0009u
#define SATURN_VDP1_HW_CMD_LOCAL     0x000Au
#define SATURN_VDP1_HW_CMD_END       0x8000u

#define SATURN_VDP1_HW_PMOD_ECD_OFF  0x0080u
#define SATURN_VDP1_HW_PMOD_SPD      0x0040u
#define SATURN_VDP1_HW_CMOD_LUT      (1u << 3)
/* Index 0 transparent (SPD clear), colour from a 16-entry lookup table. */
#define SATURN_VDP1_HW_GLYPH_PMOD    (SATURN_VDP1_HW_PMOD_ECD_OFF | SATURN_VDP1_HW_CMOD_LUT)
#define SATURN_VDP1_HW_RECT_PMOD     (SATURN_VDP1_HW_PMOD_ECD_OFF | SATURN_VDP1_HW_PMOD_SPD)

typedef struct saturn_vdp1_hw_cmd {
    uint16_t ctrl, link, pmod, colr, srca, size;
    int16_t  xa, ya, xb, yb, xc, yc, xd, yd;
    uint16_t grda, reserved;
} saturn_vdp1_hw_cmd_t;

/* Byte addresses within VDP1 VRAM. */
typedef struct saturn_vdp1_hw_layout {
    uint32_t first_slot;    /* command slot of the first prim */
    uint32_t slot_cap;      /* slots from first_slot, the END included */
    uint32_t lut_addr;      /* SATURN_VDP1_MAX_COLORS tables of 32 bytes */
    uint32_t tex_addr;
    uint32_t tex_size;
} saturn_vdp1_hw_layout_t;

/* A program that owns VDP1 (no SGL): clip + local coords in slots 0-1. */
#define SATURN_VDP1_HW_OWNED_FIRST_SLOT 2u
#define SATURN_VDP1_HW_OWNED_LUT_ADDR   0x10000u
#define SATURN_VDP1_HW_OWNED_TEX_ADDR   0x10200u
extern const saturn_vdp1_hw_layout_t saturn_vdp1_hw_owned_layout;

static inline void saturn_vdp1_hw_encode_glyph(saturn_vdp1_hw_cmd_t* c,
                                               int16_t x, int16_t y,
                                               uint16_t w, uint16_t h,
                                               uint32_t tex_addr,
                                               uint32_t lut_addr)
{
    c->ctrl = SATURN_VDP1_HW_CMD_SPRITE;
    c->link = 0;
    c->pmod = SATURN_VDP1_HW_GLYPH_PMOD;
    c->colr = (uint16_t)(lut_addr >> 3);
    c->srca = (uint16_t)(tex_addr >> 3);
    c->size = (uint16_t)(((w >> 3) << 8) | (h & 0xFFu));
    c->xa = x; c->ya = y;
    c->xb = 0; c->yb = 0; c->xc = 0; c->yc = 0; c->xd = 0; c->yd = 0;
    c->grda = 0; c->reserved = 0;
}

/* Polygon vertices are inclusive: a w x h rect ends at x + w - 1. */
static inline void saturn_vdp1_hw_encode_rect(saturn_vdp1_hw_cmd_t* c,
                                              int16_t x, int16_t y,
                                              uint16_t w, uint16_t h,
                                              saturn_vdp1_color_t color)
{
    int16_t x1 = (int16_t)(x + (int16_t)w - 1);
    int16_t y1 = (int16_t)(y + (int16_t)h - 1);
    c->ctrl = SATURN_VDP1_HW_CMD_POLYGON;
    c->link = 0;
    c->pmod = SATURN_VDP1_HW_RECT_PMOD;
    c->colr = color;
    c->srca = 0; c->size = 0;
    c->xa = x;  c->ya = y;
    c->xb = x1; c->yb = y;
    c->xc = x1; c->yc = y1;
    c->xd = x;  c->yd = y1;
    c->grda = 0; c->reserved = 0;
}

/* Entry 0 is never drawn; every other index draws in color. */
static inline void saturn_vdp1_hw_lut(uint16_t lut[16], saturn_vdp1_color_t color)
{
    int i;
    lut[0] = 0;
    for (i = 1; i < 16; ++i) lut[i] = color;
}

void saturn_vdp1_hw_write_cmd(volatile uint16_t* vram, uint32_t slot,
                              const saturn_vdp1_hw_cmd_t* c);
void saturn_vdp1_hw_write_end(volatile uint16_t* vram, uint32_t slot);
/* System clip to w x h and local coordinates (0,0) in slots 0 and 1. */
void saturn_vdp1_hw_write_header(volatile uint16_t* vram, uint16_t w, uint16_t h);
/* Colour tables, then prims low to high, then END. Returns prims written;
 * fewer than f->n_prims when slot_cap ran out. */
uint16_t saturn_vdp1_hw_write_frame(volatile uint16_t* vram,
                                    const saturn_vdp1_hw_layout_t* l,
                                    const saturn_vdp1_frame_t* f);
/* tex and size must be even. */
saturn_result_t saturn_vdp1_hw_upload(volatile uint16_t* vram,
                                      const saturn_vdp1_hw_layout_t* l,
                                      uint32_t tex, const uint8_t* data,
                                      uint32_t size);

#ifdef __cplusplus
}
#endif
#endif /* SATURN_VDP1_HW_H */

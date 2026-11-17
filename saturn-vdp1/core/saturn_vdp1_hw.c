/*
 * libs/saturn-vdp1/core/saturn_vdp1_hw.c — writes a frame's prims into a
 * VDP1 command table. Portable: vram is real VDP1 VRAM on Saturn and an
 * array in the host model.
 */

#include <saturn_vdp1/hw.h>

const saturn_vdp1_hw_layout_t saturn_vdp1_hw_owned_layout = {
    SATURN_VDP1_HW_OWNED_FIRST_SLOT,
    SATURN_VDP1_MAX_PRIMS + 1u,
    SATURN_VDP1_HW_OWNED_LUT_ADDR,
    SATURN_VDP1_HW_OWNED_TEX_ADDR,
    SATURN_VDP1_HW_VRAM_BYTES - SATURN_VDP1_HW_OWNED_TEX_ADDR
};

void saturn_vdp1_hw_write_cmd(volatile uint16_t* vram, uint32_t slot,
                              const saturn_vdp1_hw_cmd_t* c)
{
    volatile uint16_t* d = vram + slot * (SATURN_VDP1_HW_CMD_BYTES / 2u);
    d[1]  = c->link; d[2]  = c->pmod; d[3]  = c->colr;
    d[4]  = c->srca; d[5]  = c->size;
    d[6]  = (uint16_t)c->xa; d[7]  = (uint16_t)c->ya;
    d[8]  = (uint16_t)c->xb; d[9]  = (uint16_t)c->yb;
    d[10] = (uint16_t)c->xc; d[11] = (uint16_t)c->yc;
    d[12] = (uint16_t)c->xd; d[13] = (uint16_t)c->yd;
    d[14] = c->grda; d[15] = 0;
    d[0]  = c->ctrl;
}

void saturn_vdp1_hw_write_end(volatile uint16_t* vram, uint32_t slot)
{
    saturn_vdp1_hw_cmd_t c = { SATURN_VDP1_HW_CMD_END, 0, 0, 0, 0, 0,
                               0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    saturn_vdp1_hw_write_cmd(vram, slot, &c);
}

void saturn_vdp1_hw_write_header(volatile uint16_t* vram, uint16_t w, uint16_t h)
{
    saturn_vdp1_hw_cmd_t c = { SATURN_VDP1_HW_CMD_SYSCLIP, 0, 0, 0, 0, 0,
                               0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    c.xc = (int16_t)(w - 1);
    c.yc = (int16_t)(h - 1);
    saturn_vdp1_hw_write_cmd(vram, 0, &c);
    c.ctrl = SATURN_VDP1_HW_CMD_LOCAL;
    c.xc = 0; c.yc = 0;
    saturn_vdp1_hw_write_cmd(vram, 1, &c);
}

uint16_t saturn_vdp1_hw_write_frame(volatile uint16_t* vram,
                                    const saturn_vdp1_hw_layout_t* l,
                                    const saturn_vdp1_frame_t* f)
{
    saturn_vdp1_hw_cmd_t c;
    uint16_t lut[16];
    uint16_t i, n;
    int k;

    for (i = 0; i < f->n_colors && i < SATURN_VDP1_MAX_COLORS; ++i) {
        volatile uint16_t* d = vram + (l->lut_addr + i * SATURN_VDP1_HW_LUT_BYTES) / 2u;
        saturn_vdp1_hw_lut(lut, f->colors[i]);
        for (k = 0; k < 16; ++k) d[k] = lut[k];
    }

    n = f->n_prims;
    if (l->slot_cap == 0) return 0;
    if (n > l->slot_cap - 1u) n = (uint16_t)(l->slot_cap - 1u);

    for (i = 0; i < n; ++i) {
        const saturn_vdp1_prim_t* p = &f->prims[i];
        if (p->kind == SATURN_VDP1_PRIM_GLYPH) {
            saturn_vdp1_hw_encode_glyph(&c, p->x, p->y, p->w, p->h,
                                        l->tex_addr + p->tex,
                                        l->lut_addr + (uint32_t)p->lut * SATURN_VDP1_HW_LUT_BYTES);
        } else {
            saturn_vdp1_hw_encode_rect(&c, p->x, p->y, p->w, p->h, p->color);
        }
        saturn_vdp1_hw_write_cmd(vram, l->first_slot + i, &c);
    }
    saturn_vdp1_hw_write_end(vram, l->first_slot + n);
    return n;
}

saturn_result_t saturn_vdp1_hw_upload(volatile uint16_t* vram,
                                      const saturn_vdp1_hw_layout_t* l,
                                      uint32_t tex, const uint8_t* data,
                                      uint32_t size)
{
    volatile uint16_t* d;
    uint32_t i;
    if ((tex | size) & 1u)                     return SATURN_ERR_INVALID;
    if (tex > l->tex_size || size > l->tex_size - tex) return SATURN_ERR_NO_SPACE;
    d = vram + (l->tex_addr + tex) / 2u;
    for (i = 0; i < size; i += 2u) {
        d[i / 2u] = (uint16_t)((data[i] << 8) | data[i + 1u]);
    }
    return SATURN_OK;
}

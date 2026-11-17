/*
 * libs/saturn-vdp1/saturn — SGL-shell VDP1 backend: prims written as
 * hardware commands straight into VDP1 VRAM, after SGL's own slots 0..3.
 *
 * SGL rebuilds slots 0..3 every vblank, ending in an END at slot 3. Our
 * slSynchFunction callback (and saturn_vdp1_patch_now from the main loop)
 * turns slot 3 into LOCAL_COORD(0,0) so VDP1 walks on into slot 4+.
 * Callers must slInitSynch() before saturn_vdp1_init() or the callback
 * never fires and nothing past slot 3 draws.
 *
 * Coordinates are screen pixels from the top-left of the 320x224 area.
 */

#include <saturn_vdp1.h>
#include <saturn_vdp1/hw.h>
#include <saturn_vdp1/pal.h>

#include "sgl_defs.h"

#include <string.h>

#define VDP1_VRAM           0x25C00000u
#define VDP1_EWDR           0x25D00006u
#define VDP1_EDSR           0x25D00010u
#define VDP1_EDSR_CEF       0x0002u
#define VDP1_CMD_BYTES      0x20u
#define VDP1_USER_FIRST     4u
/* Gouraud tables start at VRAM 0x2100 = slot 264; user slots stop at 259. */
#define VDP1_SLOT_CAP       260u
/* SGL's CGADDRESS: texture area above SGL's tables. */
#define VDP1_LUT_ADDR       0x10000u
#define VDP1_TEX_ADDR       (VDP1_LUT_ADDR + SATURN_VDP1_MAX_COLORS * SATURN_VDP1_HW_LUT_BYTES)

#define VDP2_PRISA          0x25F800F0u
#define VDP2_PRISB          0x25F800F2u
#define VDP2_PRISC          0x25F800F4u
#define VDP2_PRISD          0x25F800F6u
#define VDP2_PRINA          0x25F800F8u

#define CTRL_POLYGON        0x0004u
#define CTRL_LOCAL_COORD    0x000Au
#define CTRL_END            0x8000u

#define PMOD_ECD_DISABLE    0x0080u
#define PMOD_SPD_OPAQUE     0x0040u
#define PMOD_CMOD_RGB       (5u << 3)
#define RECT_PMOD           (PMOD_ECD_DISABLE | PMOD_SPD_OPAQUE | PMOD_CMOD_RGB)

typedef saturn_vdp1_hw_cmd_t vdp1_hw_cmd_t;

static int g_have_frame;     /* slot 3 is patched only once a real list exists */

/* NBG0 text (priority 7) stays above our sprites (priority 4). */
static const Uint16  k_prisa = 0x0404;
static const Uint16  k_prina = 0x0007;
static const Uint16  k_ewdr  = 0x0000;

/* This backend's polygons end at x + w (one pixel wider than hw.h's
 * inclusive rects); kept as the lobby is tuned to it. */
static void encode_polygon(vdp1_hw_cmd_t* cmd,
                           int16_t x, int16_t y,
                           uint16_t w, uint16_t h,
                           uint16_t rgb555)
{
    int16_t x2 = (int16_t)(x + (int16_t)w);
    int16_t y2 = (int16_t)(y + (int16_t)h);

    memset(cmd, 0, sizeof(*cmd));
    cmd->ctrl = CTRL_POLYGON;
    cmd->pmod = RECT_PMOD;
    cmd->colr = rgb555;
    cmd->xa = x;  cmd->ya = y;
    cmd->xb = x2; cmd->yb = y;
    cmd->xc = x2; cmd->yc = y2;
    cmd->xd = x;  cmd->yd = y2;
}

static void vram_write_cmd(uint32_t slot, const vdp1_hw_cmd_t* src)
{
    volatile vdp1_hw_cmd_t* dst = (volatile vdp1_hw_cmd_t*)
        (uintptr_t)(VDP1_VRAM + slot * VDP1_CMD_BYTES);

    dst->ctrl = src->ctrl; dst->link = src->link;
    dst->pmod = src->pmod; dst->colr = src->colr;
    dst->srca = src->srca; dst->size = src->size;
    dst->xa = src->xa; dst->ya = src->ya;
    dst->xb = src->xb; dst->yb = src->yb;
    dst->xc = src->xc; dst->yc = src->yc;
    dst->xd = src->xd; dst->yd = src->yd;
    dst->grda = src->grda; dst->reserved = 0;
}

static void vram_write_end(uint32_t slot)
{
    volatile vdp1_hw_cmd_t* dst = (volatile vdp1_hw_cmd_t*)
        (uintptr_t)(VDP1_VRAM + slot * VDP1_CMD_BYTES);
    dst->link = 0; dst->pmod = 0; dst->colr = 0;
    dst->srca = 0; dst->size = 0;
    dst->xa = 0; dst->ya = 0; dst->xb = 0; dst->yb = 0;
    dst->xc = 0; dst->yc = 0; dst->xd = 0; dst->yd = 0;
    dst->grda = 0; dst->reserved = 0;
    dst->ctrl = (Uint16)CTRL_END;
}

static void patch_slot3(void)
{
    volatile vdp1_hw_cmd_t* slot3 = (volatile vdp1_hw_cmd_t*)
        (uintptr_t)(VDP1_VRAM + 3 * VDP1_CMD_BYTES);

    if (!g_have_frame) return;

    /* Coordinates before CTRL: VDP1 must never see LOCAL_COORD with stale data. */
    slot3->xa = 0;
    slot3->ya = 0;
    slot3->ctrl = (Uint16)CTRL_LOCAL_COORD;
}

static void write_priority_regs(void)
{
    *(volatile Uint16*)(uintptr_t)VDP2_PRISA = k_prisa;
    *(volatile Uint16*)(uintptr_t)VDP2_PRISB = k_prisa;
    *(volatile Uint16*)(uintptr_t)VDP2_PRISC = k_prisa;
    *(volatile Uint16*)(uintptr_t)VDP2_PRISD = k_prisa;
    *(volatile Uint16*)(uintptr_t)VDP2_PRINA = k_prina;
    *(volatile Uint16*)(uintptr_t)VDP1_EWDR  = k_ewdr;
}

static void vblank_callback(void)
{
    patch_slot3();
    write_priority_regs();
}

static saturn_result_t sat_init(void* ctx, uint16_t w, uint16_t h)
{
    (void)ctx; (void)w; (void)h;

    slSpriteColMode(SPR_PAL_RGB);
    slSpriteType(0);
    slPrioritySpr0(4);
    slSynchFunction(vblank_callback);

    g_have_frame = 0;
    return SATURN_OK;
}

static void sat_shutdown(void* ctx)
{
    (void)ctx;
}

static void write_luts(const saturn_vdp1_frame_t* f)
{
    uint16_t lut[16];
    uint16_t i;
    int k;
    for (i = 0; i < f->n_colors && i < SATURN_VDP1_MAX_COLORS; ++i) {
        volatile Uint16* d = (volatile Uint16*)(uintptr_t)
            (VDP1_VRAM + VDP1_LUT_ADDR + i * SATURN_VDP1_HW_LUT_BYTES);
        saturn_vdp1_hw_lut(lut, f->colors[i]);
        for (k = 0; k < 16; ++k) d[k] = lut[k];
    }
}

static saturn_result_t sat_flush_frame(void* ctx, const saturn_vdp1_frame_t* f)
{
    uint16_t i, n = f->n_prims;
    vdp1_hw_cmd_t cmd;

    (void)ctx;
    if (n > VDP1_SLOT_CAP - VDP1_USER_FIRST - 1) {
        n = (uint16_t)(VDP1_SLOT_CAP - VDP1_USER_FIRST - 1);
    }

    /* VDP1 must have finished the previous list before we overwrite it. */
    while (!(*(volatile Uint16*)(uintptr_t)VDP1_EDSR & VDP1_EDSR_CEF)) {
    }

    write_luts(f);
    /* Low to high, END last, so the list is never terminated early. */
    for (i = 0; i < n; ++i) {
        const saturn_vdp1_prim_t* p = &f->prims[i];
        if (p->kind == SATURN_VDP1_PRIM_GLYPH) {
            saturn_vdp1_hw_encode_glyph(&cmd, p->x, p->y, p->w, p->h,
                                        VDP1_TEX_ADDR + p->tex,
                                        VDP1_LUT_ADDR + (uint32_t)p->lut * SATURN_VDP1_HW_LUT_BYTES);
        } else {
            encode_polygon(&cmd, p->x, p->y, p->w, p->h, p->color);
        }
        vram_write_cmd(VDP1_USER_FIRST + i, &cmd);
    }
    vram_write_end(VDP1_USER_FIRST + n);

    g_have_frame = 1;
    return SATURN_OK;
}

static saturn_result_t sat_upload(void* ctx, uint32_t tex,
                                  const uint8_t* data, uint32_t size)
{
    volatile Uint16* d;
    uint32_t i;
    (void)ctx;
    if ((tex | size) & 1u) return SATURN_ERR_INVALID;
    if (VDP1_TEX_ADDR + tex + size > SATURN_VDP1_HW_VRAM_BYTES) return SATURN_ERR_NO_SPACE;
    d = (volatile Uint16*)(uintptr_t)(VDP1_VRAM + VDP1_TEX_ADDR + tex);
    for (i = 0; i < size; i += 2u) {
        d[i / 2u] = (Uint16)((data[i] << 8) | data[i + 1u]);
    }
    return SATURN_OK;
}

static const saturn_vdp1_pal_t k_pal = {
    sat_init, sat_shutdown, NULL, NULL, sat_flush_frame, sat_upload
};

void saturn_vdp1_register_saturn_pal(void)
{
    saturn_vdp1_install_pal(&k_pal);
}

/* Main-loop companion to the vblank callback, right after slSynch(): SGL
 * can rewrite slot 3 between the callback and the draw. */
void saturn_vdp1_patch_now(void)
{
    patch_slot3();
    write_priority_regs();
}

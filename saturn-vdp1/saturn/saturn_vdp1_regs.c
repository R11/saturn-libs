/*
 * libs/saturn-vdp1/saturn/saturn_vdp1_regs.c — SGL-free VDP1 backend: the
 * command table written straight to VDP1 VRAM. See saturn_vdp1/regs.h.
 */

#include <saturn_vdp1.h>
#include <saturn_vdp1/hw.h>
#include <saturn_vdp1/pal.h>
#include <saturn_vdp1/regs.h>

#define VDP1_VRAM       ((volatile uint16_t*)0x25C00000u)
#define VDP1_EDSR       (*(volatile uint16_t*)0x25D00010u)
#define VDP1_EDSR_CEF   0x0002u
/* Bounded so a VDP1 that never draws (PTMR still 0) cannot hang the caller. */
#define CEF_SPIN_LIMIT  400000u

static uint16_t g_w, g_h;

static void wait_draw_end(void)
{
    uint32_t n = 0;
    while (!(VDP1_EDSR & VDP1_EDSR_CEF) && ++n < CEF_SPIN_LIMIT) {}
}

static saturn_result_t regs_init(void* ctx, uint16_t w, uint16_t h)
{
    (void)ctx;
    g_w = w;
    g_h = h;
    return SATURN_OK;
}

static void regs_shutdown(void* ctx) { (void)ctx; }

static saturn_result_t regs_flush_frame(void* ctx, const saturn_vdp1_frame_t* f)
{
    (void)ctx;
    wait_draw_end();
    saturn_vdp1_hw_write_header(VDP1_VRAM, g_w, g_h);
    saturn_vdp1_hw_write_frame(VDP1_VRAM, &saturn_vdp1_hw_owned_layout, f);
    return SATURN_OK;
}

static saturn_result_t regs_upload(void* ctx, uint32_t tex,
                                   const uint8_t* data, uint32_t size)
{
    (void)ctx;
    return saturn_vdp1_hw_upload(VDP1_VRAM, &saturn_vdp1_hw_owned_layout, tex, data, size);
}

static const saturn_vdp1_pal_t k_pal = {
    regs_init, regs_shutdown, 0, 0, regs_flush_frame, regs_upload
};

void saturn_vdp1_register_regs_pal(void)
{
    saturn_vdp1_install_pal(&k_pal);
}

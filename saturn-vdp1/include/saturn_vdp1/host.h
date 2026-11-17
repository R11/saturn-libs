/*
 * libs/saturn-vdp1/host.h — host model of the SGL-free backend. The PAL
 * writes the same command table the Saturn register backend writes, into
 * an array; render() then rasterises that table into an RGB555 buffer.
 * It understands only what this lib emits: axis-aligned polygons, LUT-mode
 * normal sprites, system clip and local coordinates.
 */

#ifndef SATURN_VDP1_HOST_H
#define SATURN_VDP1_HOST_H

#include <stdint.h>
#include <saturn_vdp1/hw.h>
#include <saturn_vdp1/pal.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct saturn_vdp1_host {
    uint16_t          vram[SATURN_VDP1_HW_VRAM_BYTES / 2u];
    uint16_t          screen_w, screen_h;
    uint16_t          last_written;   /* prims written by the last flush */
    uint32_t          unsupported;    /* commands render() could not draw */
    saturn_vdp1_pal_t pal;
} saturn_vdp1_host_t;

/* Installs h as the saturn-vdp1 PAL. */
void saturn_vdp1_host_install(saturn_vdp1_host_t* h);
/* Clears fb to 0 and draws the command table in h->vram. */
void saturn_vdp1_host_render(saturn_vdp1_host_t* h, uint16_t* fb,
                             uint16_t fb_w, uint16_t fb_h);

#ifdef __cplusplus
}
#endif
#endif /* SATURN_VDP1_HOST_H */

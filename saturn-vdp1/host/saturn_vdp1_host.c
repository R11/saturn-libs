/*
 * libs/saturn-vdp1/host/saturn_vdp1_host.c — see saturn_vdp1/host.h.
 */

#include <saturn_vdp1/host.h>

#include <string.h>

static saturn_result_t host_init(void* ctx, uint16_t w, uint16_t h)
{
    saturn_vdp1_host_t* s = (saturn_vdp1_host_t*)ctx;
    memset(s->vram, 0, sizeof(s->vram));
    s->screen_w = w;
    s->screen_h = h;
    s->last_written = 0;
    saturn_vdp1_hw_write_end(s->vram, 0);
    return SATURN_OK;
}

static void host_shutdown(void* ctx) { (void)ctx; }

static saturn_result_t host_flush_frame(void* ctx, const saturn_vdp1_frame_t* f)
{
    saturn_vdp1_host_t* s = (saturn_vdp1_host_t*)ctx;
    saturn_vdp1_hw_write_header(s->vram, s->screen_w, s->screen_h);
    s->last_written = saturn_vdp1_hw_write_frame(s->vram, &saturn_vdp1_hw_owned_layout, f);
    return SATURN_OK;
}

static saturn_result_t host_upload(void* ctx, uint32_t tex,
                                   const uint8_t* data, uint32_t size)
{
    saturn_vdp1_host_t* s = (saturn_vdp1_host_t*)ctx;
    return saturn_vdp1_hw_upload(s->vram, &saturn_vdp1_hw_owned_layout, tex, data, size);
}

void saturn_vdp1_host_install(saturn_vdp1_host_t* h)
{
    memset(&h->pal, 0, sizeof(h->pal));
    h->pal.init        = host_init;
    h->pal.shutdown    = host_shutdown;
    h->pal.flush_frame = host_flush_frame;
    h->pal.upload      = host_upload;
    h->pal.ctx         = h;
    h->unsupported     = 0;
    saturn_vdp1_install_pal(&h->pal);
}

static uint8_t vram_byte(const uint16_t* vram, uint32_t addr)
{
    uint16_t w = vram[(addr % SATURN_VDP1_HW_VRAM_BYTES) / 2u];
    return (uint8_t)((addr & 1u) ? (w & 0xFFu) : (w >> 8));
}

typedef struct {
    uint16_t* fb;
    int fb_w, fb_h, clip_x1, clip_y1;
} target_t;

static void plot(const target_t* t, int x, int y, uint16_t c)
{
    if (x < 0 || y < 0 || x > t->clip_x1 || y > t->clip_y1) return;
    if (x >= t->fb_w || y >= t->fb_h) return;
    t->fb[y * t->fb_w + x] = c;
}

void saturn_vdp1_host_render(saturn_vdp1_host_t* h, uint16_t* fb,
                             uint16_t fb_w, uint16_t fb_h)
{
    target_t t;
    int lx = 0, ly = 0;
    uint32_t slot;

    t.fb = fb; t.fb_w = fb_w; t.fb_h = fb_h;
    t.clip_x1 = fb_w - 1; t.clip_y1 = fb_h - 1;
    memset(fb, 0, (size_t)fb_w * fb_h * sizeof(*fb));

    for (slot = 0; slot < SATURN_VDP1_HW_VRAM_BYTES / SATURN_VDP1_HW_CMD_BYTES; ++slot) {
        const uint16_t* d = &h->vram[slot * (SATURN_VDP1_HW_CMD_BYTES / 2u)];
        uint16_t ctrl = d[0], pmod = d[2], colr = d[3], srca = d[4], size = d[5];
        int xa = (int16_t)d[6], ya = (int16_t)d[7];
        int xc = (int16_t)d[10], yc = (int16_t)d[11];

        if (ctrl & SATURN_VDP1_HW_CMD_END) break;
        if ((ctrl & 0x7000u) != 0) { h->unsupported++; continue; }

        switch (ctrl & 0x000Fu) {
        case SATURN_VDP1_HW_CMD_SYSCLIP:
            t.clip_x1 = xc; t.clip_y1 = yc;
            break;
        case SATURN_VDP1_HW_CMD_LOCAL:
            lx = xa; ly = ya;
            break;
        case SATURN_VDP1_HW_CMD_POLYGON: {
            int x, y;
            int x0 = xa < xc ? xa : xc, x1 = xa < xc ? xc : xa;
            int y0 = ya < yc ? ya : yc, y1 = ya < yc ? yc : ya;
            for (y = y0; y <= y1; ++y)
                for (x = x0; x <= x1; ++x) plot(&t, lx + x, ly + y, colr);
            break;
        }
        case SATURN_VDP1_HW_CMD_SPRITE: {
            int w = ((size >> 8) & 0x3F) * 8, hgt = size & 0xFF, x, y;
            uint32_t tex = (uint32_t)srca * 8u, lut = (uint32_t)colr * 8u;
            if (((pmod >> 3) & 7u) != 1u) { h->unsupported++; break; }
            for (y = 0; y < hgt; ++y) {
                for (x = 0; x < w; ++x) {
                    uint32_t px = (uint32_t)(y * w + x);
                    uint8_t  b  = vram_byte(h->vram, tex + px / 2u);
                    uint8_t  ix = (uint8_t)((px & 1u) ? (b & 0x0Fu) : (b >> 4));
                    if (ix == 0 && !(pmod & SATURN_VDP1_HW_PMOD_SPD)) continue;
                    plot(&t, lx + xa + x, ly + ya + y,
                         h->vram[((lut + ix * 2u) % SATURN_VDP1_HW_VRAM_BYTES) / 2u]);
                }
            }
            break;
        }
        default:
            h->unsupported++;
            break;
        }
    }
}

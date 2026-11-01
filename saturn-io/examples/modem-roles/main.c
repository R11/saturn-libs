/* modem-roles: unattended end-to-end test of the saturn-io modem layer.
 * Cycles dial/poll, wait/poll, dial/IRQ, wait/IRQ through the public API:
 * connect, raw hello + echo check, hang-up, DCD before and after. */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include <saturn_io/net.h>
#include <saturn_base/font_8x8.h>

#ifndef DIAL_NUMBER
#define DIAL_NUMBER "#10*0*0*22#"
#endif
#ifndef WAIT_NUMBER
#define WAIT_NUMBER "#023#"
#endif

#define REG16(a) (*(volatile uint16_t *)(a))
#define VDP2_REG(off) REG16(0x25F80000u + (off))
#define VDP2_VRAM     ((volatile uint16_t *)0x25E00000u)
#define TVSTAT        VDP2_REG(0x04)

/* ---- display: NBG0 512x256 RGB555 bitmap, 8x16 cells, 40x14 ---- */

#define COLS 40
#define ROWS 14
#define C_BG     0x8000
#define C_WHITE  0xFFFF
#define C_GREEN  0x83E0
#define C_RED    0x801F
#define C_YELLOW 0x83FF
#define C_CYAN   0xFFE0
#define C_GREY   0xC631

static char     g_text[ROWS][COLS];
static uint16_t g_color[ROWS];
static uint32_t g_drawn[ROWS][COLS];

static void vdp2_init(void)
{
    for (uint32_t off = 0; off < 0x120; off += 2) VDP2_REG(off) = 0;
    for (uint32_t i = 0; i < 512u * 256u; i++) VDP2_VRAM[i] = C_BG;
    VDP2_REG(0x10) = 0x4444;
    VDP2_REG(0x12) = 0xFFFF;
    VDP2_REG(0x14) = 0x4444;
    for (uint32_t off = 0x16; off <= 0x1E; off += 2) VDP2_REG(off) = 0xFFFF;
    VDP2_REG(0x20) = 0x0001;   /* BGON: NBG0 */
    VDP2_REG(0x28) = 0x0032;   /* NBG0 bitmap 512x256, 32768 colours */
    VDP2_REG(0x78) = 0x0001;
    VDP2_REG(0x7C) = 0x0001;
    VDP2_REG(0xF8) = 0x0007;
    VDP2_REG(0x00) = 0x8000;   /* display on, 320x224 */
    for (int r = 0; r < ROWS; r++) {
        memset(g_text[r], ' ', COLS);
        g_color[r] = C_WHITE;
        for (int c = 0; c < COLS; c++) g_drawn[r][c] = 0xFFFFFFFFu;
    }
}

static void draw_cell(int row, int col, char ch, uint16_t color)
{
    const uint8_t *g = (ch >= 32 && ch <= 126) ? &saturn_font_8x8[(ch - 32) * 8] : 0;
    volatile uint16_t *p = VDP2_VRAM + (row * 16) * 512 + col * 8;
    for (int y = 0; y < 8; y++) {
        uint8_t bits = g ? g[y] : 0;
        for (int x = 0; x < 8; x++) {
            uint16_t v = (bits & (0x80 >> x)) ? color : C_BG;
            p[x] = v;
            p[x + 512] = v;
        }
        p += 1024;
    }
}

static void present(void)
{
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            uint32_t key = ((uint32_t)g_color[r] << 8) | (uint8_t)g_text[r][c];
            if (g_drawn[r][c] != key) {
                draw_cell(r, c, g_text[r][c], g_color[r]);
                g_drawn[r][c] = key;
            }
        }
}

typedef struct { char b[COLS]; int n; } line_t;

static void ls(line_t *l, const char *s) { while (*s && l->n < COLS) l->b[l->n++] = *s++; }
static void lc(line_t *l, char c) { if (l->n < COLS) l->b[l->n++] = c; }
static void lu(line_t *l, uint32_t v)
{
    char t[10]; int i = 0;
    do { t[i++] = (char)('0' + v % 10); v /= 10; } while (v && i < 10);
    while (i) lc(l, t[--i]);
}
static void lx(line_t *l, uint32_t v, int digits)
{
    while (digits--) lc(l, "0123456789ABCDEF"[(v >> (digits * 4)) & 0xF]);
}
static void lput(int row, uint16_t color, const line_t *l)
{
    memset(g_text[row], ' ', COLS);
    memcpy(g_text[row], l->b, (size_t)l->n);
    g_color[row] = color;
}
static void sput(int row, uint16_t color, const char *s)
{
    line_t l = { .n = 0 }; ls(&l, s); lput(row, color, &l);
}

/* ---- frame clock ---- */

static uint32_t g_frames, g_fps = 60;
static bool g_last_vb;

static void tick(void)
{
    bool vb = (TVSTAT & 0x0008) != 0;
    if (vb && !g_last_vb) { g_frames++; present(); }
    g_last_vb = vb;
}

static bool before(uint32_t deadline) { return (int32_t)(g_frames - deadline) < 0; }

static void wait_secs(uint32_t secs)
{
    uint32_t end = g_frames + secs * g_fps;
    while (before(end)) tick();
}

static void set_imask(uint32_t level)
{
    uint32_t sr;
    __asm__ volatile("stc sr,%0" : "=r"(sr));
    sr = (sr & ~0xF0u) | ((level & 0xFu) << 4);
    __asm__ volatile("ldc %0,sr" : : "r"(sr) : "memory");
}

/* ---- rows ---- */

enum { R_HEAD, R_ROLE, R_STATUS, R_RESULT, R_MODEM, R_ECHO, R_RX, R_HEX,
       R_HANGUP, R_IRQ, R_BLANK, R_TOT_POLL, R_TOT_IRQ, R_LAST };

static void on_status(const char *msg, void *user)
{
    (void)user;
    line_t l = { .n = 0 };
    ls(&l, "  "); ls(&l, msg);
    lput(R_STATUS, C_YELLOW, &l);
    present();
}

static void on_frame(const uint8_t *p, uint16_t len, void *user)
{
    (void)p; (void)len; (void)user;
}

/* ---- raw RX history ---- */

static uint8_t  g_hist[512];
static uint32_t g_hist_n;

static void show_rx(void)
{
    line_t a = { .n = 0 }, h = { .n = 0 };
    uint32_t n = g_hist_n < 37 ? g_hist_n : 37;
    ls(&a, "RX ");
    for (uint32_t k = g_hist_n - n; k < g_hist_n; k++) {
        uint8_t b = g_hist[k % sizeof(g_hist)];
        lc(&a, (b >= 0x20 && b < 0x7F) ? (char)b : '.');
    }
    n = g_hist_n < 12 ? g_hist_n : 12;
    ls(&h, "HX");
    for (uint32_t k = g_hist_n - n; k < g_hist_n; k++) { lc(&h, ' '); lx(&h, g_hist[k % sizeof(g_hist)], 2); }
    lput(R_RX, C_GREY, &a);
    lput(R_HEX, C_GREY, &h);
}

static bool hist_has(const char *s)
{
    uint32_t len = (uint32_t)strlen(s);
    uint32_t start = g_hist_n > sizeof(g_hist) ? g_hist_n - sizeof(g_hist) : 0;
    for (uint32_t i = start; i + len <= g_hist_n; i++) {
        uint32_t k = 0;
        while (k < len && g_hist[(i + k) % sizeof(g_hist)] == (uint8_t)s[k]) k++;
        if (k == len) return true;
    }
    return false;
}

static void collect(uint32_t secs, const char *want)
{
    uint8_t buf[64];
    uint32_t end = g_frames + secs * g_fps;
    while (before(end)) {
        tick();
        int n = saturn_io_read_raw(buf, sizeof(buf));
        for (int i = 0; i < n; i++) g_hist[g_hist_n++ % sizeof(g_hist)] = buf[i];
        if (n) show_rx();
        if (want && hist_has(want)) break;
    }
}

/* ---- one run ---- */

static uint32_t g_runs, g_pass[2][2], g_tries[2][2];

static void show_totals(void)
{
    for (int irq = 0; irq < 2; irq++) {
        line_t l = { .n = 0 };
        ls(&l, irq ? "IRQ  " : "POLL ");
        ls(&l, "DIAL "); lu(&l, g_pass[irq][0]); lc(&l, '/'); lu(&l, g_tries[irq][0]);
        ls(&l, "  WAIT "); lu(&l, g_pass[irq][1]); lc(&l, '/'); lu(&l, g_tries[irq][1]);
        lput(irq ? R_TOT_IRQ : R_TOT_POLL, C_CYAN, &l);
    }
}

static bool run_once(int wait_role, int irq)
{
    saturn_io_config_t cfg = SATURN_IO_DEFAULTS;
    char hello[40];
    line_t l = { .n = 0 };
    bool ok = false;

    for (int r = R_STATUS; r <= R_IRQ; r++) sput(r, C_GREY, "");
    ls(&l, wait_role ? "WAIT " WAIT_NUMBER : "DIAL " DIAL_NUMBER);
    ls(&l, irq ? "  IRQ" : "  POLL");
    lput(R_ROLE, C_WHITE, &l);
    present();

    cfg.profile = SATURN_IO_PROFILE_XBAND;
    cfg.on_frame = on_frame;
    cfg.on_status = on_status;
    cfg.mode = wait_role ? SATURN_IO_MODE_ANSWER : SATURN_IO_MODE_DIAL;
    cfg.dial_number = wait_role ? WAIT_NUMBER : DIAL_NUMBER;
    cfg.dial_timeout_secs = wait_role ? 150 : 40;
    cfg.advanced.use_irq = irq != 0;
    cfg.advanced.monitor_dcd = false;   /* sampled explicitly below */

    if (saturn_io_init(&cfg) != SATURN_IO_OK) {
        sput(R_RESULT, C_RED, "INIT FAILED");
        return false;
    }

    saturn_io_status_t st = saturn_io_connect();
    const saturn_io_at_t *at = saturn_io_get_at();
    char resp[32];
    saturn_io_last_modem_response(resp, sizeof(resp));

    l.n = 0;
    ls(&l, "MODEM "); ls(&l, resp); ls(&l, "  "); ls(&l, saturn_io_at_state_name(at->state));
    lput(R_MODEM, C_GREY, &l);

    l.n = 0;
    if (st == SATURN_IO_OK) {
        ls(&l, "CONNECT OK  DCD "); lu(&l, (uint32_t)saturn_io_modem_dcd());
        if (wait_role) { ls(&l, at->local_connect ? " LOCAL+" : " "); ls(&l, at->ring_seen ? "RING" : "NORING"); }
        lput(R_RESULT, C_GREEN, &l);
    } else {
        ls(&l, "FAIL "); ls(&l, saturn_io_status_name(st));
        ls(&l, " / "); ls(&l, saturn_io_at_error_name(at->error));
        lput(R_RESULT, C_RED, &l);
    }
    present();

    if (st == SATURN_IO_OK) {
        g_hist_n = 0;
        l.n = 0;
        ls(&l, "SATURN-HELLO-"); ls(&l, wait_role ? "W" : "D"); lu(&l, g_runs); ls(&l, "\r\n");
        memcpy(hello, l.b, (size_t)l.n);
        hello[l.n] = '\0';

        if (!wait_role) collect(2, 0);   /* the far end may still be setting up */
        bool echo = false;
        int dcd_call = saturn_io_modem_dcd();
        for (int attempt = 0; attempt < 3 && !echo; attempt++) {
            saturn_io_write_raw((const uint8_t *)hello, (int)strlen(hello));
            collect(3, hello);
            echo = hist_has(hello);
        }
        collect(1, 0);
        l.n = 0;
        ls(&l, echo ? "ECHO PASS" : "ECHO FAIL");
        ls(&l, hist_has("MAC-HELLO") ? "  MAC-HELLO" : "  no greeting");
        ls(&l, "  DCD "); lu(&l, (uint32_t)dcd_call);
        lput(R_ECHO, echo ? C_GREEN : C_RED, &l);
        present();

        saturn_io_disconnect();
        at = saturn_io_get_at();
        int dcd_after = saturn_io_modem_dcd();
        l.n = 0;
        ls(&l, "HANGUP "); ls(&l, saturn_io_at_state_name(at->state));
        ls(&l, at->dcd_dropped ? "  DCD DROPPED" : "  DCD HELD");
        ls(&l, "  NOW "); lu(&l, (uint32_t)dcd_after);
        bool hung = at->state == SATURN_IO_AT_HUNG_UP && at->dcd_dropped && dcd_after == 0;
        lput(R_HANGUP, hung ? C_GREEN : C_RED, &l);
        ok = echo && hung;
    }

    saturn_io_stats_t s = saturn_io_get_stats();
    l.n = 0;
    ls(&l, "IRQ "); lu(&l, s.irq_count); ls(&l, " RXB "); lu(&l, s.bytes_received);
    ls(&l, " LERR "); lu(&l, s.line_errors); ls(&l, " OVF "); lu(&l, s.irq_overflows);
    ls(&l, " BPS "); lu(&l, s.baud_rate);
    lput(R_IRQ, C_GREY, &l);

    saturn_io_shutdown();
    return ok;
}

int main(void)
{
    vdp2_init();
    g_fps = (TVSTAT & 0x0001) ? 50 : 60;
    set_imask(0);   /* A-Bus interrupt is level 1 */
    sput(R_HEAD, C_CYAN, "SATURN-IO MODEM ROLES  BOOT");
    show_totals();
    present();

    for (;;) {
        int wait_role = (int)(g_runs & 1);
        int irq = (int)((g_runs >> 1) & 1);
        g_runs++;
        line_t l = { .n = 0 };
        ls(&l, "SATURN-IO MODEM ROLES  RUN "); lu(&l, g_runs);
        ls(&l, "  T "); lu(&l, g_frames / g_fps);
        lput(R_HEAD, C_CYAN, &l);

        g_tries[irq][wait_role]++;
        if (run_once(wait_role, irq)) g_pass[irq][wait_role]++;
        show_totals();
        sput(R_STATUS, C_GREY, "  next run in 15 s");
        wait_secs(15);
    }
}

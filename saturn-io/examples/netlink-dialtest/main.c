/* netlink-dialtest: boots, probes the NetLink UART by polling and by
 * SCU A-Bus interrupt, dials, shows everything on screen, repeats. */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include <saturn_io/uart.h>
#include <saturn_io/modem.h>
#include <saturn_base/font_8x8.h>

#ifndef DIAL_STRING
#define DIAL_STRING "#10*0*0*22#"
#endif
#ifndef BAUD_DIVISOR
#define BAUD_DIVISOR 1
#endif

#define REG8(a)  (*(volatile uint8_t *)(a))
#define REG16(a) (*(volatile uint16_t *)(a))
#define REG32(a) (*(volatile uint32_t *)(a))

#define VDP2_REG(off) REG16(0x25F80000u + (off))
#define VDP2_VRAM     ((volatile uint16_t *)0x25E00000u)
#define TVSTAT        VDP2_REG(0x04)

#define SCU_IST   REG32(0x25FE00A4u)
#define SCU_AIACK REG32(0x25FE00A8u)
#define SCU_ASR0  REG32(0x25FE00B0u)

#define IMS_ALL_MASKED  0x0000BFFFu
#define IMS_ABUS        (1u << 15)
#define VEC_ABUS_FIRST  0x50
#define VEC_EXT12       0x5C
#define IRQ_STORM_LIMIT 50000u

static const saturn_uart16550_t uart = { 0x25895001u, 4, 1 };   /* retail quirk 0x00 */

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
    VDP2_REG(0x10) = 0x4444;   /* CYCA0L: NBG0 bitmap reads */
    VDP2_REG(0x12) = 0xFFFF;
    VDP2_REG(0x14) = 0x4444;   /* CYCA1L */
    VDP2_REG(0x16) = 0xFFFF;
    VDP2_REG(0x18) = 0xFFFF;
    VDP2_REG(0x1A) = 0xFFFF;
    VDP2_REG(0x1C) = 0xFFFF;
    VDP2_REG(0x1E) = 0xFFFF;
    VDP2_REG(0x20) = 0x0001;   /* BGON: NBG0 */
    VDP2_REG(0x28) = 0x0032;   /* CHCTLA: NBG0 bitmap 512x256, 32768 colours */
    VDP2_REG(0x78) = 0x0001;   /* ZMXIN0 = 1.0 */
    VDP2_REG(0x7C) = 0x0001;   /* ZMYIN0 = 1.0 */
    VDP2_REG(0xF8) = 0x0007;   /* PRINA: NBG0 priority 7 */
    VDP2_REG(0x00) = 0x8000;   /* TVMD: display on, 320x224 */
    for (int r = 0; r < ROWS; r++) {
        memset(g_text[r], ' ', COLS);
        g_color[r] = C_WHITE;
        for (int c = 0; c < COLS; c++) g_drawn[r][c] = 0xFFFFFFFFu;
    }
}

static void draw_cell(int row, int col, char ch, uint16_t color)
{
    const uint8_t *g = saturn_font_glyph((unsigned char)ch);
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

/* ---- frame clock from VDP2 TVSTAT VBLANK ---- */

static uint32_t g_frames, g_fps;
static bool g_last_vb;

static void tick(void)
{
    bool vb = (TVSTAT & 0x0008) != 0;
    if (vb && !g_last_vb) { g_frames++; present(); }
    g_last_vb = vb;
}

static bool before(uint32_t deadline) { return (int32_t)(g_frames - deadline) < 0; }

/* ---- interrupt state ---- */

#define RING 256
static volatile uint8_t  g_ring[RING];
static volatile uint32_t g_ring_head, g_ring_tail;
static volatile uint32_t g_irq_count[16], g_irq_total, g_irq_bytes;
static volatile uint32_t g_last_vec, g_last_ist, g_last_iir;
static volatile bool     g_storm;

/* BIOS interrupt services (retail XBAND installs its handlers this way).
 * Handlers are plain functions; the BIOS wrapper saves registers and returns. */
#define SYS_SETUINT(vec, fn) ((**(void (**)(uint32_t, void *))0x06000300u)((vec), (fn)))
#define SYS_CHGSCUIM(and_mask, or_mask) \
    ((**(void (**)(uint32_t, uint32_t))0x06000344u)((and_mask), (or_mask)))

static void abus_handler(uint32_t vec)
{
    uint32_t i = (vec - VEC_ABUS_FIRST) & 15;
    g_irq_count[i]++;
    g_irq_total++;
    g_last_vec = vec;
    g_last_iir = saturn_uart_reg_read(&uart, SATURN_UART_IIR);
    for (int n = 0; n < 32 &&
         (saturn_uart_reg_read(&uart, SATURN_UART_LSR) & SATURN_UART_LSR_DR); n++) {
        g_ring[g_ring_head % RING] = saturn_uart_reg_read(&uart, SATURN_UART_RBR);
        g_ring_head++;
        g_irq_bytes++;
    }
    g_last_ist = SCU_IST;
    SCU_IST = ~(1u << (16 + i));   /* writing 0 clears; 1 keeps */
    SCU_AIACK = 1;                 /* re-enable A-Bus interrupt acceptance */
    if (g_irq_total > IRQ_STORM_LIMIT) {
        saturn_uart_reg_write(&uart, SATURN_UART_IER, 0);
        g_storm = true;
    }
    (void)SCU_IST;                 /* flush the writes before returning */
}

#define ABUS_ENTRY(v) static void abus_##v(void) { abus_handler(0x##v); }
ABUS_ENTRY(50) ABUS_ENTRY(51) ABUS_ENTRY(52) ABUS_ENTRY(53)
ABUS_ENTRY(54) ABUS_ENTRY(55) ABUS_ENTRY(56) ABUS_ENTRY(57)
ABUS_ENTRY(58) ABUS_ENTRY(59) ABUS_ENTRY(5A) ABUS_ENTRY(5B)
ABUS_ENTRY(5C) ABUS_ENTRY(5D) ABUS_ENTRY(5E) ABUS_ENTRY(5F)

static void (*const abus_entries[16])(void) = {
    abus_50, abus_51, abus_52, abus_53, abus_54, abus_55, abus_56, abus_57,
    abus_58, abus_59, abus_5A, abus_5B, abus_5C, abus_5D, abus_5E, abus_5F,
};

static void set_imask(uint32_t level)
{
    uint32_t sr;
    __asm__ volatile("stc sr,%0" : "=r"(sr));
    sr = (sr & ~0xF0u) | ((level & 0xFu) << 4);
    __asm__ volatile("ldc %0,sr" : : "r"(sr) : "memory");
}

static void irq_arm(void)
{
    set_imask(15);
    saturn_uart_reg_write(&uart, SATURN_UART_IER, 0);
    saturn_uart_flush_rx(&uart);
    for (int v = 0; v < 16; v++) SYS_SETUINT(VEC_ABUS_FIRST + v, (void *)abus_entries[v]);
    SCU_IST = 0x0000FFFFu;
    SCU_AIACK = 1;
    SYS_CHGSCUIM(~IMS_ABUS, IMS_ALL_MASKED & ~IMS_ABUS);
    saturn_uart_reg_write(&uart, SATURN_UART_MCR,
        SATURN_UART_MCR_DTR | SATURN_UART_MCR_RTS | SATURN_UART_MCR_OUT2);
    saturn_uart_reg_write(&uart, SATURN_UART_IER, SATURN_UART_IER_RDA);
    set_imask(0);   /* external 12 is SCU level 1 */
}

static void irq_disarm(void)
{
    set_imask(15);
    saturn_uart_reg_write(&uart, SATURN_UART_IER, 0);
    SYS_CHGSCUIM(0xFFFFFFFFu, IMS_ALL_MASKED);
}

/* ---- receive path: bytes -> history + modem lines ---- */

static bool     g_irq_mode;
static uint8_t  g_hist[COLS];
static uint32_t g_hist_n;
static char     g_cur[SATURN_IO_MODEM_LINE_MAX];
static int      g_cur_n;
static char     g_lines[3][COLS];
static saturn_io_modem_result_t g_last_result;
static uint32_t g_results_seen;
static char     g_last_line[COLS];

static void show_bytes(void)
{
    line_t a = { .n = 0 }, h = { .n = 0 };
    ls(&a, "RX ");
    uint32_t n = g_hist_n < 37 ? g_hist_n : 37;
    for (uint32_t k = g_hist_n - n; k < g_hist_n; k++) {
        uint8_t b = g_hist[k % COLS];
        lc(&a, (b >= 0x20 && b < 0x7F) ? (char)b : '.');
    }
    ls(&h, "HX");
    n = g_hist_n < 12 ? g_hist_n : 12;
    for (uint32_t k = g_hist_n - n; k < g_hist_n; k++) { lc(&h, ' '); lx(&h, g_hist[k % COLS], 2); }
    lput(10, C_GREY, &a);
    lput(11, C_GREY, &h);
    for (int r = 0; r < 2; r++) { line_t l = { .n = 0 }; ls(&l, "  > "); ls(&l, g_lines[r + 1]); lput(7 + r, C_WHITE, &l); }
}

static void feed(uint8_t b)
{
    g_hist[g_hist_n % COLS] = b;
    g_hist_n++;
    if (b == '\r' || b == '\n') {
        if (g_cur_n == 0) return;
        g_cur[g_cur_n] = '\0';
        memmove(g_lines[0], g_lines[1], sizeof(g_lines[0]) * 2);
        memset(g_lines[2], 0, COLS);
        strncpy(g_lines[2], g_cur, COLS - 5);
        saturn_io_modem_result_t r = saturn_io_modem_parse_response(g_cur);
        if (r != SATURN_IO_MODEM_UNKNOWN) {
            g_last_result = r;
            g_results_seen++;
            memset(g_last_line, 0, COLS);
            strncpy(g_last_line, g_cur, 24);
        }
        g_cur_n = 0;
    } else if (g_cur_n < (int)sizeof(g_cur) - 1) {
        g_cur[g_cur_n++] = (char)b;
    }
}

static uint32_t pump(void)
{
    uint32_t got = 0;
    if (g_irq_mode) {
        while (g_ring_tail != g_ring_head) { feed(g_ring[g_ring_tail % RING]); g_ring_tail++; got++; }
    } else {
        while (got < 64 && saturn_uart_rx_ready(&uart)) {
            feed(saturn_uart_reg_read(&uart, SATURN_UART_RBR));
            got++;
        }
    }
    if (got) show_bytes();
    return got;
}

static void reset_rx(void)
{
    g_cur_n = 0;
    g_results_seen = 0;
    g_last_result = SATURN_IO_MODEM_UNKNOWN;
}

/* Wait until `secs` elapse or a final result code arrives. */
static uint32_t wait_result(uint32_t secs, bool stop_on_result, uint32_t *bytes)
{
    uint32_t end = g_frames + secs * g_fps;
    while (before(end)) {
        tick();
        *bytes += pump();
        if (stop_on_result && g_results_seen) break;
    }
    return g_results_seen;
}

static void wait_secs(uint32_t secs)
{
    uint32_t dummy = 0;
    wait_result(secs, false, &dummy);
}

static const char *result_name(saturn_io_modem_result_t r)
{
    switch (r) {
    case SATURN_IO_MODEM_OK:          return "OK";
    case SATURN_IO_MODEM_ERROR:       return "ERROR";
    case SATURN_IO_MODEM_CONNECT:     return "CONNECT";
    case SATURN_IO_MODEM_NO_CARRIER:  return "NO CARRIER";
    case SATURN_IO_MODEM_BUSY:        return "BUSY";
    case SATURN_IO_MODEM_NO_DIALTONE: return "NO DIALTONE";
    case SATURN_IO_MODEM_NO_ANSWER:   return "NO ANSWER";
    case SATURN_IO_MODEM_RING:        return "RING";
    default:                          return "NO REPLY";
    }
}

/* Raw reads, no quirk write: shows whether the cart answers at all (a stuck
 * bus reads the same byte everywhere). */
static void show_regs(void)
{
    line_t l = { .n = 0 };
    ls(&l, "REG");
    for (int r = 0; r < 8; r++) { lc(&l, ' '); lx(&l, SATURN_UART_REG_RAW(&uart, r), 2); }
    ls(&l, " ID "); lx(&l, *(volatile uint8_t *)0x24FFFFFFu, 2);
    ls(&l, " Q "); lx(&l, *(volatile uint8_t *)0x2580502Du, 2);
    lput(9, C_GREY, &l);
}

/* ---- the test ---- */

static uint32_t g_runs, g_p_pass, g_i_pass, g_connects;

static void show_totals(void)
{
    line_t l = { .n = 0 };
    ls(&l, "TOT P "); lu(&l, g_p_pass); lc(&l, '/'); lu(&l, g_runs);
    ls(&l, " I "); lu(&l, g_i_pass); lc(&l, '/'); lu(&l, g_runs);
    ls(&l, " C "); lu(&l, g_connects); lc(&l, '/'); lu(&l, g_runs);
    lput(12, C_CYAN, &l);
}

static void show_header(uint32_t run_start)
{
    line_t l = { .n = 0 };
    ls(&l, "NETLINK DIALTEST  RUN "); lu(&l, g_runs);
    ls(&l, "  T "); lu(&l, (g_frames - run_start) / g_fps); lc(&l, 's');
    lput(0, C_CYAN, &l);
}

static bool phase_poll(void)
{
    uint32_t bytes = 0;
    g_irq_mode = false;
    saturn_uart_reg_write(&uart, SATURN_UART_IER, 0);
    saturn_uart_flush_rx(&uart);
    reset_rx();
    sput(2, C_YELLOW, "P POLL AT  ...");
    saturn_uart_puts(&uart, "AT\r");
    uint32_t end = g_frames + 2 * g_fps;
    while (before(end) && g_last_result != SATURN_IO_MODEM_OK) {
        tick();
        bytes += pump();
    }
    bool ok = g_last_result == SATURN_IO_MODEM_OK;
    line_t l = { .n = 0 };
    ls(&l, ok ? "P POLL AT  PASS" : "P POLL AT  FAIL");
    ls(&l, "  rx "); lu(&l, bytes); ls(&l, "  "); ls(&l, result_name(g_last_result));
    lput(2, ok ? C_GREEN : C_RED, &l);
    return ok;
}

static bool phase_irq(void)
{
    uint32_t bytes = 0;
    g_irq_mode = true;
    reset_rx();
    for (int v = 0; v < 16; v++) g_irq_count[v] = 0;
    g_irq_total = g_irq_bytes = 0;
    g_last_vec = 0; g_last_ist = 0; g_last_iir = 0;
    g_storm = false;
    sput(3, C_YELLOW, "I IRQ AT   ...");
    irq_arm();
    saturn_uart_puts(&uart, "AT\r");
    uint32_t end = g_frames + 2 * g_fps;
    while (before(end) && g_last_result != SATURN_IO_MODEM_OK) {
        tick();
        bytes += pump();
    }
    uint32_t n12 = g_irq_count[VEC_EXT12 - VEC_ABUS_FIRST];
    bool ok = g_last_result == SATURN_IO_MODEM_OK && n12 > 0 && !g_storm;
    uint32_t ist_now = SCU_IST;
    bool dr_left = false;
    if (!ok) {
        irq_disarm();
        g_irq_mode = false;
        dr_left = (saturn_uart_read_lsr(&uart) & SATURN_UART_LSR_DR) != 0;
    }

    line_t l = { .n = 0 };
    ls(&l, ok ? "I IRQ AT   PASS" : "I IRQ AT   FAIL");
    ls(&l, "  irq "); lu(&l, n12); ls(&l, " rx "); lu(&l, g_irq_bytes);
    if (g_storm) ls(&l, " STORM");
    lput(3, ok ? C_GREEN : C_RED, &l);

    line_t d = { .n = 0 };
    ls(&d, "  oth "); lu(&d, g_irq_total - n12);
    ls(&d, " v"); lx(&d, g_last_vec, 2);
    ls(&d, " IIR "); lx(&d, g_last_iir, 2);
    ls(&d, " IST "); lx(&d, ist_now >> 16, 4);
    ls(&d, " DR "); lc(&d, dr_left ? '1' : '0');
    lput(4, C_GREY, &d);
    return ok;
}

static void hangup(void)
{
    uint32_t bytes = 0;
    sput(13, C_YELLOW, "HANGUP ...");
    wait_secs(1);
    saturn_uart_puts(&uart, "+++");
    wait_secs(1);
    reset_rx();
    saturn_uart_puts(&uart, "ATH\r");
    wait_result(2, true, &bytes);
    bool ok = g_last_result == SATURN_IO_MODEM_OK;
    saturn_uart_reg_write(&uart, SATURN_UART_MCR, SATURN_UART_MCR_RTS | SATURN_UART_MCR_OUT2);
    wait_secs(1);
    saturn_uart_reg_write(&uart, SATURN_UART_MCR,
        SATURN_UART_MCR_DTR | SATURN_UART_MCR_RTS | SATURN_UART_MCR_OUT2);
    line_t l = { .n = 0 };
    ls(&l, "HANGUP "); ls(&l, result_name(g_last_result));
    lput(13, ok ? C_GREEN : C_YELLOW, &l);
}

static void phase_dial(void)
{
    uint32_t bytes = 0;
    reset_rx();
    sput(5, C_WHITE, "D ATDT" DIAL_STRING);
    line_t l = { .n = 0 };
    ls(&l, g_irq_mode ? "  IRQ  " : "  POLL ");
    ls(&l, "DIALING ...");
    lput(6, C_YELLOW, &l);
    saturn_uart_puts(&uart, "ATDT" DIAL_STRING "\r");

    uint32_t end = g_frames + 12 * g_fps;
    while (before(end)) {
        tick();
        bytes += pump();
        if (g_results_seen && g_last_result != SATURN_IO_MODEM_OK &&
            g_last_result != SATURN_IO_MODEM_RING) break;
    }
    bool connected = g_last_result == SATURN_IO_MODEM_CONNECT;
    bool final = g_results_seen && g_last_result != SATURN_IO_MODEM_OK &&
                 g_last_result != SATURN_IO_MODEM_RING;
    l.n = 0;
    ls(&l, g_irq_mode ? "  IRQ  " : "  POLL ");
    ls(&l, final ? g_last_line : "NO REPLY");
    lput(6, connected ? C_GREEN : C_RED, &l);
    if (connected) {
        g_connects++;
        wait_secs(3);   /* show whatever the far end sends */
        hangup();
    } else {
        sput(13, C_GREY, "HANGUP skipped");
    }
}

int main(void)
{
    vdp2_init();
    g_fps = (TVSTAT & 0x0001) ? 50 : 60;
    sput(0, C_CYAN, "NETLINK DIALTEST  BOOT");
    sput(1, C_YELLOW, "SMPC NEON ...");
    present();

    /* Retail XBAND: IREG0-2 = 00 00 F0 before NEOFF/NEON, then ASR0 = 0x21. */
    REG8(0x20100001u) = 0x00;
    REG8(0x20100003u) = 0x00;
    REG8(0x20100005u) = 0xF0;
    bool smpc = saturn_netlink_smpc_enable();
    SCU_ASR0 = 0x00000021u;
    sput(1, C_YELLOW, smpc ? "NEON OK  UART ..." : "NEON TIMEOUT  UART ...");
    present();
    bool det = saturn_uart_detect(&uart);
    line_t l = { .n = 0 };
    ls(&l, smpc ? "NEON OK " : "NEON TIMEOUT ");
    ls(&l, det ? "UART OK " : "UART NONE ");
    ls(&l, "DIV "); lu(&l, BAUD_DIVISOR); ls(&l, " 8N1");
    lput(1, (smpc && det) ? C_GREEN : C_RED, &l);
    present();

    for (;;) {
        g_runs++;
        uint32_t run_start = g_frames;
        for (int r = 2; r < 12; r++) if (r != 9) sput(r, C_GREY, "");
        sput(13, C_GREY, "");
        memset(g_lines, 0, sizeof(g_lines));
        show_header(run_start);
        show_totals();

        irq_disarm();
        show_regs();
        saturn_uart_init(&uart, BAUD_DIVISOR);
        if (phase_poll()) g_p_pass++;
        show_header(run_start);
        if (phase_irq()) g_i_pass++;
        show_header(run_start);
        phase_dial();
        irq_disarm();
        g_irq_mode = false;
        show_totals();

        uint32_t next = run_start + 20 * g_fps;
        while (before(next)) {
            tick();
            show_header(run_start);
        }
    }
}

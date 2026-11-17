/*
 * test_probe_safety.c -- modem detection against a fake A-bus.
 *
 * Built with -DSATURN_UART_BUS_HOOKS: every UART, quirk and settle access
 * lands in bus_read/bus_write below, so the test sees each address the
 * library touches. Cases: no modem (open bus or a held bus), a backup-RAM
 * cartridge in CS1 whose bytes read like a 16550, a present modem, a modem
 * that answers late, an opt-in extra window, and the polled detection API
 * stepped once per frame.
 */

#include <stdio.h>
#include <string.h>

#include "saturn_io/net.h"
#include "saturn_io/uart.h"

static int failures;
static void check(const char* label, int ok)
{
    printf("%-60s : %s\n", label, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

/* ---- fake bus ---- */

enum { WIN_OPEN_FF, WIN_HELD, WIN_MODEM };

#define UART_BASE   0x05895001u     /* physical, cache-through bits stripped */
#define QUIRK_ADDR  0x0582503Du
#define CART_SIZE   0x100000u

static struct {
    int      win;
    bool     cart;
    uint32_t alt_uart;          /* 0, or the physical base of a second 16550 (stride 4) */
    uint32_t boot_ms;           /* modem reads FOREIGN until the clock passes this */
    uint8_t  bus;               /* value a floating bus holds */
    uint8_t  reg[8];
    uint8_t  alt_reg[8];
    long     writes, writes_outside, lsr_reads, reads, scr_writes, smpc_waits;
    uint32_t last_write_addr;
} b;

static uint8_t cart_ram[CART_SIZE], cart_snap[CART_SIZE];
static uint32_t ms;

static uint32_t clock_ms(void* user) { (void)user; return ++ms; }

volatile uint8_t* saturn_smpc_test_sf(void)
{
    static volatile uint8_t sf;
    b.smpc_waits++;
    sf = 0;                         /* the SMPC finishes every command at once */
    return &sf;
}

static uint8_t uart_read(uint8_t* reg, int r)
{
    switch (r) {
    case 0:  return 0;
    case 2:  return (uint8_t)((reg[2] & 1) ? 0xC1 : 0x01);
    case 5:  return 0x60;
    case 6:  return 0x30;
    default: return reg[r];
    }
}

static int reg_of(uint32_t phys, uint32_t base)
{
    if (phys < base || phys > base + 28 || (phys - base) % 4) return -1;
    return (int)((phys - base) / 4);
}

uint8_t saturn_uart_bus_read(uint32_t addr)
{
    uint32_t phys = addr & 0x07FFFFFFu;
    int r = reg_of(phys, UART_BASE);
    uint8_t v = b.bus;

    b.reads++;
    if (r == 5) b.lsr_reads++;
    if (r >= 0 && b.win == WIN_OPEN_FF) v = 0xFF;
    else if (r >= 0 && b.win == WIN_MODEM) {
        if (ms < b.boot_ms) v = (r == 5) ? 0x01 : 0x00;
        else v = uart_read(b.reg, r);
    } else if (b.alt_uart && reg_of(phys, b.alt_uart) >= 0) {
        v = uart_read(b.alt_reg, reg_of(phys, b.alt_uart));
    } else if (b.cart && phys >= 0x04000000u && phys < 0x05000000u) {
        v = cart_ram[phys % CART_SIZE];
    }
    b.bus = v;
    return v;
}

void saturn_uart_bus_write(uint32_t addr, uint8_t v)
{
    uint32_t phys = addr & 0x07FFFFFFu;
    int r = reg_of(phys, UART_BASE);

    b.writes++;
    if (r == 7) b.scr_writes++;
    b.last_write_addr = phys;
    b.bus = v;
    if (r < 0 && phys != QUIRK_ADDR) b.writes_outside++;
    if (r >= 0 && b.win == WIN_MODEM && ms >= b.boot_ms) b.reg[r] = v;
    else if (b.alt_uart && reg_of(phys, b.alt_uart) >= 0) b.alt_reg[reg_of(phys, b.alt_uart)] = v;
    else if (b.cart && phys >= 0x04000000u && phys < 0x05000000u) cart_ram[phys % CART_SIZE] = v;
}

/* A formatted backup cart whose bytes under 0x04895001 read like an idle 16550. */
static void fill_cart(void)
{
    static const uint8_t like_uart[8] = { 0x00, 0x00, 0xC1, 0x03, 0x0B, 0x60, 0x30, 0x00 };
    for (uint32_t i = 0; i < CART_SIZE; i++) cart_ram[i] = (uint8_t)(i * 7u);
    for (int n = 0; n < 8; n++) cart_ram[(0x895001u + 4u * n) % CART_SIZE] = like_uart[n];
    memcpy(cart_snap, cart_ram, CART_SIZE);
}

static void reset_bus(int win, bool cart)
{
    memset(&b, 0, sizeof(b));
    b.win = win;
    b.cart = cart;
    b.bus = 0xFF;
    ms = 0;
    if (cart) fill_cart();
}

static bool cart_untouched(void) { return memcmp(cart_ram, cart_snap, CART_SIZE) == 0; }

/* ---- library setup ---- */

static bool extended_settle;
static void on_frame(const uint8_t* p, uint16_t len, void* user) { (void)p; (void)len; (void)user; }
static void on_status(const char* msg, void* user)
{
    (void)user;
    if (strstr(msg, "Extended settle")) extended_settle = true;
}

static void lib_init(saturn_io_profile_t profile, const saturn_io_uart_addr_t* extra, int n)
{
    saturn_io_config_t cfg = SATURN_IO_DEFAULTS;
    cfg.on_frame = on_frame;
    cfg.on_status = on_status;
    cfg.profile = profile;
    cfg.mode = SATURN_IO_MODE_DIAL;
    cfg.dial_number = "5551234";
    cfg.advanced.clock_ms = clock_ms;
#ifndef PROBE_TEST_AGAINST_MAIN
    cfg.advanced.extra_uart_addrs = extra;
    cfg.advanced.extra_uart_addr_count = n;
#else
    (void)extra; (void)n;
#endif
    extended_settle = false;
    saturn_io_init(&cfg);
}

static void lib_done(void) { saturn_io_release(); }

static const char* name_of(int win, bool cart, const char* what)
{
    static char s[96];
    snprintf(s, sizeof(s), "%s %s%s", what,
             win == WIN_OPEN_FF ? "open bus" : "held bus", cart ? " + cart" : "");
    return s;
}

static void no_modem_cases(int win, bool cart)
{
    char label[128];

    /* is_modem_present, both profiles */
    for (int p = 0; p < 2; p++) {
        reset_bus(win, cart);
        lib_init(p ? SATURN_IO_PROFILE_XBAND : SATURN_IO_PROFILE_DEFAULT, 0, 0);
        bool found = saturn_io_is_modem_present();
        snprintf(label, sizeof(label), "%s: %s", name_of(win, cart, "present?"), p ? "xband" : "default");
        check(label, !found && b.writes == 0 && cart_untouched());
        if (p) {
            snprintf(label, sizeof(label), "%s: gives up early", name_of(win, cart, "present? xband"));
            check(label, ms < 1000);
        }
        lib_done();
    }

    /* blocking connect, default profile */
    reset_bus(win, cart);
    lib_init(SATURN_IO_PROFILE_DEFAULT, 0, 0);
    saturn_io_status_t st = saturn_io_connect();
    check(name_of(win, cart, "connect default: NO_MODEM, nothing written"),
          st == SATURN_IO_ERR_NO_MODEM && b.writes == 0 && cart_untouched());
    check(name_of(win, cart, "connect default: no extended settle"), !extended_settle);
    lib_done();

    /* blocking connect, XBAND profile */
    reset_bus(win, cart);
    lib_init(SATURN_IO_PROFILE_XBAND, 0, 0);
    st = saturn_io_connect();
    check(name_of(win, cart, "connect xband: NO_MODEM, nothing written"),
          st == SATURN_IO_ERR_NO_MODEM && b.writes == 0 && cart_untouched());
    check(name_of(win, cart, "connect xband: gives up early"), ms < 1000);
    lib_done();

    /* open, XBAND profile */
    reset_bus(win, cart);
    lib_init(SATURN_IO_PROFILE_XBAND, 0, 0);
    st = saturn_io_open();
    check(name_of(win, cart, "open xband: NO_MODEM, nothing written"),
          st == SATURN_IO_ERR_NO_MODEM && b.writes == 0 && cart_untouched());
    lib_done();

    /* async connect, both profiles */
    for (int p = 0; p < 2; p++) {
        reset_bus(win, cart);
        lib_init(p ? SATURN_IO_PROFILE_XBAND : SATURN_IO_PROFILE_DEFAULT, 0, 0);
        saturn_io_connect_start();
        saturn_io_connect_tick_result_t r = SATURN_IO_TICK_IN_PROGRESS;
        int ticks = 0;
        while (r == SATURN_IO_TICK_IN_PROGRESS && ticks < 1000) { r = saturn_io_connect_tick(); ticks++; }
        snprintf(label, sizeof(label), "%s: %s", name_of(win, cart, "async"), p ? "xband" : "default");
        check(label, r == SATURN_IO_TICK_ERR_NO_MODEM && b.writes == 0 && cart_untouched());
        if (p) {
            snprintf(label, sizeof(label), "%s: under 60 ticks (%d)", name_of(win, cart, "async xband"), ticks);
            check(label, ticks < 60);
        }
        lib_done();
    }
}

static void modem_cases(void)
{
    const saturn_uart16550_t* u;

    for (int p = 0; p < 2; p++) {
        reset_bus(WIN_MODEM, true);
        lib_init(p ? SATURN_IO_PROFILE_XBAND : SATURN_IO_PROFILE_DEFAULT, 0, 0);
        bool found = saturn_io_is_modem_present();
        u = saturn_io_get_uart();
        check(p ? "modem + cart: present? xband finds 0x25895001/4"
                : "modem + cart: present? default finds 0x25895001/4",
              found && u && u->base == 0x25895001u && u->stride == 4);
        check(p ? "modem + cart: xband writes only the UART window"
                : "modem + cart: default writes only the UART window",
              b.writes_outside == 0 && cart_untouched());
        lib_done();
    }

    /* XBAND open with the modem already up: found before any power-up. */
    reset_bus(WIN_MODEM, true);
    lib_init(SATURN_IO_PROFILE_XBAND, 0, 0);
    check("modem + cart: open xband OK, cart untouched",
          saturn_io_open() == SATURN_IO_OK && b.writes_outside == 0 && cart_untouched());
    lib_done();

    /* A modem whose window answers (not yet a 16550) keeps the full wait. */
    reset_bus(WIN_MODEM, false);
    b.boot_ms = 1500;
    lib_init(SATURN_IO_PROFILE_XBAND, 0, 0);
    check("late modem: present? xband waits and finds it",
          saturn_io_is_modem_present() && ms >= 1500 && b.writes_outside == 0);
    lib_done();
}

#ifndef PROBE_TEST_AGAINST_MAIN
static void opt_in_cases(void)
{
    static const saturn_io_uart_addr_t alt[] = { { 0x25894001u, 4 } };

    reset_bus(WIN_OPEN_FF, false);
    b.alt_uart = 0x05894001u;
    lib_init(SATURN_IO_PROFILE_DEFAULT, 0, 0);
    check("alt window: not probed by default",
          !saturn_io_is_modem_present() && b.writes == 0);
    lib_done();

    reset_bus(WIN_OPEN_FF, false);
    b.alt_uart = 0x05894001u;
    lib_init(SATURN_IO_PROFILE_DEFAULT, alt, 1);
    bool found = saturn_io_is_modem_present();
    const saturn_uart16550_t* u = saturn_io_get_uart();
    check("alt window: found when opted in", found && u && u->base == 0x25894001u && u->stride == 4);
    lib_done();
}

/* ---- polled detection: one step per frame, the fake bus clock is the frame clock ---- */

static saturn_io_detect_result_t step_frames(saturn_io_detect_t* d, int fps, int max_frames,
                                             int* frames, long* writes_pending)
{
    saturn_io_detect_result_t r = SATURN_IO_DETECT_PENDING;
    *writes_pending = 0;
    for (*frames = 1; *frames <= max_frames; (*frames)++) {
        ms = (uint32_t)(*frames * 1000 / fps);
        r = saturn_io_detect_step(d, ms);
        if (r != SATURN_IO_DETECT_PENDING) break;
        *writes_pending += b.writes;
    }
    return r;
}

static void poll_cases(void)
{
    static const saturn_io_uart_addr_t alt[] = { { 0x25894001u, 4 } };
    saturn_io_detect_t d;
    saturn_io_detect_result_t r;
    char label[128];
    int frames;
    long wp;

    /* No modem: ABSENT after 250 ms at either frame rate, nothing written. */
    for (int win = WIN_OPEN_FF; win <= WIN_HELD; win++) {
        for (int cart = 0; cart < 2; cart++) {
            for (int fps = 50; fps <= 60; fps += 10) {
                reset_bus(win, cart);
                saturn_io_detect_begin(&d, 0, 0, 0);
                r = step_frames(&d, fps, 1000, &frames, &wp);
                snprintf(label, sizeof(label), "%s @%d: ABSENT at frame %d",
                         name_of(win, cart, "poll"), fps, frames);
                check(label, r == SATURN_IO_DETECT_ABSENT &&
                             frames == (fps == 60 ? 15 : 13) && !d.heard);
                check(name_of(win, cart, "poll: nothing written, cart intact"),
                      b.writes == 0 && cart_untouched() && b.smpc_waits == 0);
            }
        }
    }

    /* Present, with a 16550-looking cart in CS1: found at once, only the UART written. */
    reset_bus(WIN_MODEM, true);
    saturn_io_detect_begin(&d, 0, 0, 0);
    r = step_frames(&d, 60, 1000, &frames, &wp);
    check("poll modem + cart: PRESENT at frame 1, 0x25895001/4",
          r == SATURN_IO_DETECT_PRESENT && frames == 1 &&
          d.addr.base == 0x25895001u && d.addr.stride == 4);
    check("poll modem + cart: writes only the UART window",
          b.writes > 0 && b.writes_outside == 0 && cart_untouched());
    {
        long reads = b.reads, writes = b.writes;
        check("poll modem: PRESENT again with no bus access",
              saturn_io_detect_step(&d, 9999) == SATURN_IO_DETECT_PRESENT &&
              b.reads == reads && b.writes == writes);
    }

    /* Late modem: the window answers (not a 16550) until 1500 ms; full wait, found after. */
    reset_bus(WIN_MODEM, false);
    b.boot_ms = 1500;
    saturn_io_detect_begin(&d, 0, 0, 0);
    r = step_frames(&d, 60, 1000, &frames, &wp);
    check("poll late modem: PRESENT at frame 90, nothing written before",
          r == SATURN_IO_DETECT_PRESENT && frames == 90 && wp == 0 && d.heard);

    /* Too late: still answering FOREIGN at 3 s. */
    reset_bus(WIN_MODEM, false);
    b.boot_ms = 4000;
    saturn_io_detect_begin(&d, 0, 0, 0);
    r = step_frames(&d, 60, 1000, &frames, &wp);
    check("poll modem never a 16550: ABSENT at frame 180, nothing written",
          r == SATURN_IO_DETECT_ABSENT && frames == 180 && b.writes == 0);

    /* Clock runs from the caller's power-on point, not from zero. */
    reset_bus(WIN_OPEN_FF, false);
    saturn_io_detect_begin(&d, 100000u, 0, 0);
    check("poll: PENDING 249 ms after power-on",
          saturn_io_detect_step(&d, 100249u) == SATURN_IO_DETECT_PENDING);
    check("poll: ABSENT 250 ms after power-on",
          saturn_io_detect_step(&d, 100250u) == SATURN_IO_DETECT_ABSENT);

    /* Extra windows only when listed. */
    reset_bus(WIN_OPEN_FF, false);
    b.alt_uart = 0x05894001u;
    saturn_io_detect_begin(&d, 0, 0, 0);
    r = step_frames(&d, 60, 1000, &frames, &wp);
    check("poll alt window: not probed by default", r == SATURN_IO_DETECT_ABSENT && b.writes == 0);
    reset_bus(WIN_OPEN_FF, false);
    b.alt_uart = 0x05894001u;
    saturn_io_detect_begin(&d, 0, alt, 1);
    r = step_frames(&d, 60, 1000, &frames, &wp);
    check("poll alt window: found when listed",
          r == SATURN_IO_DETECT_PRESENT && d.addr.base == 0x25894001u && d.addr.stride == 4);

    /* power_on: a modem already up is kept (no SMPC); otherwise SMPC, and the clock restarts. */
    reset_bus(WIN_MODEM, false);
    saturn_io_detect_begin(&d, 0, 0, 0);
    check("power_on, modem up: true, no SMPC, PRESENT",
          saturn_io_detect_power_on(&d, 0) && b.smpc_waits == 0 &&
          saturn_io_detect_step(&d, 1) == SATURN_IO_DETECT_PRESENT);
    reset_bus(WIN_OPEN_FF, false);
    saturn_io_detect_begin(&d, 0, 0, 0);
    check("power_on, silent: true, SMPC used, nothing written",
          saturn_io_detect_power_on(&d, 500) && b.smpc_waits > 0 && b.writes == 0);
    check("power_on, silent: PENDING at 749, ABSENT at 750",
          saturn_io_detect_step(&d, 749) == SATURN_IO_DETECT_PENDING &&
          saturn_io_detect_step(&d, 750) == SATURN_IO_DETECT_ABSENT);

    /* open_at: takes the polled window; no SMPC and no scratch test. */
    reset_bus(WIN_MODEM, true);
    saturn_io_detect_begin(&d, 0, 0, 0);
    saturn_io_detect_step(&d, 0);
    lib_init(SATURN_IO_PROFILE_XBAND, 0, 0);
    b.smpc_waits = 0;
    b.scr_writes = 0;
    {
        saturn_io_status_t st = saturn_io_open_at(&d.addr);
        const saturn_uart16550_t* u = saturn_io_get_uart();
        check("open_at: OK at the polled window, no SMPC, no scratch test",
              st == SATURN_IO_OK && u && u->base == 0x25895001u && u->stride == 4 &&
              b.smpc_waits == 0 && b.scr_writes == 0 && b.writes_outside == 0 &&
              cart_untouched());
    }
    lib_done();
}
#endif

int main(void)
{
    no_modem_cases(WIN_OPEN_FF, false);
    no_modem_cases(WIN_OPEN_FF, true);
    no_modem_cases(WIN_HELD, false);
    no_modem_cases(WIN_HELD, true);
    modem_cases();
#ifndef PROBE_TEST_AGAINST_MAIN
    opt_in_cases();
    poll_cases();
#endif

    if (failures == 0) { printf("\nAll checks passed.\n"); return 0; }
    printf("\n%d check(s) failed.\n", failures);
    return 1;
}

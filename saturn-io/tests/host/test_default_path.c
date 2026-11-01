/*
 * test_default_path.c -- the default modem path against a fake 16550 + Hayes modem.
 *
 * Built with -DSATURN_UART_TEST_HOOKS so every UART register access lands
 * here. Writes an RLE register trace to argv[1] (if given) so the same
 * scenarios can be diffed against another build of the library, and
 * checks the AT byte stream.
 */

#include <stdio.h>
#include <string.h>

#include "saturn_io/net.h"
#include "saturn_io/uart.h"
#include "saturn_io_internal.h"

static int failures;
static void check(const char* label, int ok)
{
    printf("%-52s : %s\n", label, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

/* ---- fake modem ---- */

static struct {
    uint8_t reg[8], dll, dlm;
    uint8_t rxq[512];
    int     rxh, rxt;
    char    line[128];
    int     line_n;
    bool    online;
    int     plus;
    bool    dcd;
    char    tx[2048];
    int     tx_n;
} f;

static FILE* trace;
static char  last[32];
static long  repeat;

static void trace_line(const char* s)
{
    if (!trace) return;
    if (strcmp(s, last) == 0) { repeat++; return; }
    if (last[0]) fprintf(trace, repeat > 1 ? "%s x%ld\n" : "%s\n", last, repeat);
    strncpy(last, s, sizeof(last) - 1);
    repeat = 1;
}

static void q(const char* s) { while (*s) { f.rxq[f.rxt++ & 511] = (uint8_t)*s++; } }
static bool rx_ready(void) { return f.rxh != f.rxt; }

static void command(const char* c)
{
    if (strncmp(c, "ATDT", 4) == 0) { q("\r\nCONNECT 9600\r\n"); f.online = true; f.dcd = true; return; }
    if (strcmp(c, "ATS0=1") == 0)   { q("\r\nOK\r\n\r\nRING\r\n\r\nCONNECT 9600\r\n"); f.online = true; f.dcd = true; return; }
    if (strncmp(c, "ATH", 3) == 0)  { f.dcd = false; }
    if (strncmp(c, "AT", 2) == 0)   q("\r\nOK\r\n");
}

static void tx(uint8_t v)
{
    if (f.tx_n < (int)sizeof(f.tx) - 1) f.tx[f.tx_n++] = (char)v;
    if (f.online) {
        f.plus = (v == '+') ? f.plus + 1 : 0;
        if (f.plus == 3) { f.online = false; f.plus = 0; q("\r\nOK\r\n"); return; }
        f.rxq[f.rxt++ & 511] = v;                 /* far end echoes data */
        return;
    }
    if (v == '\r') {
        f.line[f.line_n] = '\0';
        if (f.line_n) command(f.line);
        f.line_n = 0;
    } else if (f.line_n < 127) {
        f.line[f.line_n++] = (char)v;
    }
}

uint8_t saturn_uart_test_read(const saturn_uart16550_t* u, int r)
{
    uint8_t v;
    bool dlab = (f.reg[3] & 0x80) != 0;
    (void)u;
    switch (r) {
    case 0:  v = dlab ? f.dll : (rx_ready() ? f.rxq[f.rxh++ & 511] : 0); break;
    case 1:  v = dlab ? f.dlm : f.reg[1]; break;
    case 2:  v = 0x01; break;
    case 5:  v = (uint8_t)(0x60 | (rx_ready() ? 1 : 0)); break;
    case 6:  v = f.dcd ? 0xB0 : 0x30; break;
    default: v = f.reg[r & 7]; break;
    }
    char t[32];
    snprintf(t, sizeof(t), "R%d=%02X", r, v);
    trace_line(t);
    return v;
}

void saturn_uart_test_write(const saturn_uart16550_t* u, int r, uint8_t v)
{
    bool dlab = (f.reg[3] & 0x80) != 0;
    (void)u;
    char t[32];
    snprintf(t, sizeof(t), "W%d=%02X", r, v);
    trace_line(t);
    if (r == 0 && dlab) f.dll = v;
    else if (r == 0)    tx(v);
    else if (r == 1 && dlab) f.dlm = v;
    else f.reg[r & 7] = v;
}

/* ---- scenarios ---- */

static int frames;
static char frame_buf[64];
static void on_frame(const uint8_t* p, uint16_t len, void* user)
{
    (void)user;
    frames++;
    memcpy(frame_buf, p, len < 63 ? len : 63);
    frame_buf[len < 63 ? len : 63] = '\0';
}

static void reset_fake(const char* name)
{
    memset(&f, 0, sizeof(f));
    frames = 0;
    if (trace) { trace_line("--"); fprintf(trace, "== %s\n", name); last[0] = '\0'; }
}

static void begin(saturn_io_mode_t mode)
{
    saturn_io_config_t cfg = SATURN_IO_DEFAULTS;
    cfg.on_frame = on_frame;
    cfg.mode = mode;
    cfg.dial_number = "5551234";
    saturn_io_init(&cfg);
    s_net.uart.base = 0x25895001u;
    s_net.uart.stride = 4;
    s_net.uart_found = true;
}

static void finish(void)
{
    s_net.initialized = false;      /* shutdown would wedge the host SMPC stub */
    s_net.uart_found = false;
    s_net.state = SATURN_IO_STATE_IDLE;
}

static const char DIAL_STREAM[] =
    "\rAT\r" "ATZ\r" "ATE0\r" "ATX3\r" "ATV1\r" "ATDT5551234\r"
    "\x00\x02hi" "+++" "ATH0\r";

int main(int argc, char** argv)
{
    if (argc > 1) trace = fopen(argv[1], "w");

    reset_fake("dial");
    begin(SATURN_IO_MODE_DIAL);
    check("dial: connect OK", saturn_io_connect() == SATURN_IO_OK);
    const uint8_t hi[2] = { 'h', 'i' };
    check("dial: send OK", saturn_io_send(hi, 2) == SATURN_IO_OK);
    saturn_io_poll();
    check("dial: echoed frame delivered", frames == 1 && strcmp(frame_buf, "hi") == 0);
    saturn_io_disconnect();
    check("dial: AT byte stream", f.tx_n == (int)sizeof(DIAL_STREAM) - 1 &&
          memcmp(f.tx, DIAL_STREAM, sizeof(DIAL_STREAM) - 1) == 0);
    if (f.tx_n != (int)sizeof(DIAL_STREAM) - 1) {
        printf("  tx (%d): ", f.tx_n);
        for (int i = 0; i < f.tx_n; i++) putchar(f.tx[i] == '\r' ? '|' : f.tx[i] >= 32 ? f.tx[i] : '.');
        putchar('\n');
    }
    finish();

    reset_fake("answer");
    begin(SATURN_IO_MODE_ANSWER);
    check("answer: ATS0=1 then CONNECT", saturn_io_connect() == SATURN_IO_OK &&
          strstr(f.tx, "ATV1\rATS0=1\r") != 0);
    finish();

    reset_fake("async dial");
    begin(SATURN_IO_MODE_DIAL);
    saturn_io_connect_start();
    saturn_io_connect_tick_result_t r = SATURN_IO_TICK_IN_PROGRESS;
    for (int i = 0; i < 100 && r == SATURN_IO_TICK_IN_PROGRESS; i++) r = saturn_io_connect_tick();
    check("async dial: TICK_OK", r == SATURN_IO_TICK_OK);
    check("async dial: same stream as blocking up to ATDT",
          strncmp(f.tx, DIAL_STREAM, strlen("\rAT\rATZ\rATE0\rATX3\rATV1\rATDT5551234\r")) == 0);
    finish();

    reset_fake("raw");
    begin(SATURN_IO_MODE_DIAL);
    check("raw: refused before connect", saturn_io_write_raw((const uint8_t*)"x", 1) == 0);
    check("raw: connect OK", saturn_io_connect() == SATURN_IO_OK);
    check("raw: DCD reads high", saturn_io_modem_dcd() == 1);
    check("raw: write_raw sends unframed", saturn_io_write_raw((const uint8_t*)"xy", 2) == 2 &&
          f.tx_n >= 2 && memcmp(f.tx + f.tx_n - 2, "xy", 2) == 0);
    {
        uint8_t rb[8];
        int n = saturn_io_read_raw(rb, sizeof(rb));
        check("raw: read_raw returns the echo, no framer", n == 2 && memcmp(rb, "xy", 2) == 0 &&
              frames == 0);
    }
    finish();

    reset_fake("handover");
    begin(SATURN_IO_MODE_DIAL);
    check("handover: connect OK", saturn_io_connect() == SATURN_IO_OK);
    check("handover: returns OK", saturn_io_handover() == SATURN_IO_OK);
    check("handover: nothing sent after the dial line",
          f.tx_n == (int)strlen("\rAT\rATZ\rATE0\rATX3\rATV1\rATDT5551234\r"));
    check("handover: call still online, DTR up, IER 0",
          f.online && f.dcd && (f.reg[4] & 0x01) && f.reg[1] == 0);
    check("handover: library idle, second call refused",
          saturn_io_get_state() == SATURN_IO_STATE_IDLE &&
          saturn_io_handover() == SATURN_IO_ERR_NOT_CONNECTED);
    finish();

    reset_fake("open");
    begin(SATURN_IO_MODE_DIAL);
    check("open: refused in the default profile", saturn_io_open() == SATURN_IO_ERR_INVALID_CONFIG);
    finish();
    {
        saturn_io_config_t cfg = SATURN_IO_DEFAULTS;
        cfg.on_frame = on_frame;
        cfg.profile = SATURN_IO_PROFILE_XBAND;
        cfg.mode = SATURN_IO_MODE_ANSWER;    /* DIAL would demand a number */
        saturn_io_init(&cfg);
        s_net.uart.base = 0x25895001u;
        s_net.uart.stride = 4;
        s_net.uart_found = true;
    }
    f.online = true;                     /* a call held by the previous program */
    f.dcd = true;
    check("open: XBAND open OK, nothing sent", saturn_io_open() == SATURN_IO_OK && f.tx_n == 0);
    check("open: DCD of the held call", saturn_io_modem_dcd() == 1);
    check("open: online marks CONNECTED", saturn_io_online() == SATURN_IO_OK &&
          saturn_io_get_state() == SATURN_IO_STATE_CONNECTED);
    {
        uint8_t rb[8];
        check("open: raw round trip", saturn_io_write_raw((const uint8_t*)"ab", 2) == 2 &&
              saturn_io_read_raw(rb, sizeof(rb)) == 2 && memcmp(rb, "ab", 2) == 0);
    }
    saturn_io_release();
    check("open: release sends nothing, call held, IER 0",
          f.tx_n == 2 && f.online && f.dcd && f.reg[1] == 0 &&
          saturn_io_get_state() == SATURN_IO_STATE_IDLE);
    finish();

    trace_line("--");
    if (trace) fclose(trace);
    if (failures == 0) { printf("\nAll checks passed.\n"); return 0; }
    printf("\n%d check(s) failed.\n", failures);
    return 1;
}

/**
 * net.c - saturn-io core implementation
 *
 * Extracted from saturn-tools' saturn/lib/net/saturn_net.c with all
 * SCP (canvas_protocol.h) coupling removed. Incoming bytes are
 * reassembled into length-prefixed frames via saturn_io_frame_*;
 * the payload is delivered to on_frame without interpretation.
 *
 * Chunked-transfer helpers and SCP-shaped framing wrappers are
 * intentionally NOT part of this library. Consumers that want those
 * (e.g. saturn-tools' SCP dispatch) layer them above saturn_io_send.
 */

#include "saturn_io/net.h"
#include "saturn_io/uart.h"
#include "saturn_io/modem.h"
#include "saturn_io/framing.h"
#include "saturn_io/transport.h"
#include "saturn_io/at.h"
#include "saturn_io_internal.h"

#include <string.h>

/* The AT engine is compiled into this unit so builds that list only net.c
 * (and connect_async.c) keep linking. */
#include "at.c"

/*============================================================================
 * UART windows
 *
 * Only the confirmed NetLink window is probed by default; anything else
 * comes from config.advanced.extra_uart_addrs.
 *============================================================================*/

const saturn_io_uart_addr_t saturn_io_unconfirmed_uart_addrs[] = {
    { 0x25895001, 2 },
    { 0x25895000, 4 },
    { 0x25895000, 2 },
    { 0x25894001, 4 },
    { 0x25894001, 2 },
};

const int saturn_io_unconfirmed_uart_addr_count =
    (int)(sizeof(saturn_io_unconfirmed_uart_addrs) / sizeof(saturn_io_unconfirmed_uart_addrs[0]));

static saturn_uart16550_t window_at(const saturn_io_uart_addr_t* extra, int i)
{
    saturn_uart16550_t u = {0};
    u.base = i == 0 ? SATURN_IO_NETLINK_UART_BASE : extra[i - 1].base;
    u.stride = i == 0 ? SATURN_IO_NETLINK_UART_STRIDE : extra[i - 1].stride;
    return u;
}

int saturn_io_uart_candidate_count(void)
{
    const saturn_io_advanced_t* adv = &s_net.config.advanced;
    return 1 + ((adv->extra_uart_addrs && adv->extra_uart_addr_count > 0)
                    ? adv->extra_uart_addr_count : 0);
}

saturn_uart16550_t saturn_io_uart_candidate(int i)
{
    return window_at(s_net.config.advanced.extra_uart_addrs, i);
}

/*============================================================================
 * Interrupt-Driven RX -- Ring Buffer (RX path)
 *
 * Single-producer (ISR writes head) / single-consumer (poll reads tail).
 * Power-of-2 size for fast index masking. No lock needed.
 *
 * At 9600 baud (960 bytes/sec) and 60 fps, ~16 bytes arrive per frame.
 * A 512-byte buffer gives ~32 frames of headroom before overflow.
 *
 * Struct type lives in saturn_io_internal.h so other TUs
 * (connect_async.c, matchmaking.c) can inspect state through the shared
 * singleton.
 *============================================================================*/

static inline void ringbuf_reset(saturn_io_ringbuf_t* rb) {
    rb->head = 0;
    rb->tail = 0;
}

static inline uint16_t ringbuf_count(const saturn_io_ringbuf_t* rb) {
    return (rb->head - rb->tail) & SATURN_IO_RINGBUF_MASK;
}

static inline bool ringbuf_empty(const saturn_io_ringbuf_t* rb) {
    return rb->head == rb->tail;
}

/*
 * ringbuf_put is only called from the Saturn UART ISR. On non-Saturn
 * hosts the ISR is absent, so ringbuf_put would be an unused static and
 * the compiler emits -Wunused-function. Gate the producer helper behind
 * __SATURN__ to keep host-side builds clean.
 */
#if defined(__SATURN__)
static inline bool ringbuf_put(saturn_io_ringbuf_t* rb, uint8_t byte) {
    uint16_t next = (rb->head + 1) & SATURN_IO_RINGBUF_MASK;
    if (next == rb->tail) return false; /* full */
    rb->buf[rb->head] = byte;
    rb->head = next;
    return true;
}
#endif

static inline uint8_t ringbuf_get(saturn_io_ringbuf_t* rb) {
    uint8_t byte = rb->buf[rb->tail];
    rb->tail = (rb->tail + 1) & SATURN_IO_RINGBUF_MASK;
    return byte;
}

/*============================================================================
 * TX Ring Buffer (optional, main-loop only)
 *
 * When advanced.tx_buffer_size > 0, saturn_io_send() copies into a
 * heap-free fixed buffer (SATURN_IO_TX_BUFFER_MAX bytes cap) and
 * returns immediately. saturn_io_poll() drains the buffer as UART
 * TX is ready. Both producer and consumer run on the main loop -- no
 * concurrency concerns.
 *
 * Struct type lives in saturn_io_internal.h.
 *============================================================================*/

static void txbuf_reset(saturn_io_txbuf_t* tb) {
    tb->head = tb->tail = tb->count = 0;
}

static uint32_t txbuf_free(const saturn_io_txbuf_t* tb) {
    return tb->cap - tb->count;
}

static bool txbuf_push(saturn_io_txbuf_t* tb, const uint8_t* data,
                        uint32_t len) {
    if (len > txbuf_free(tb)) return false;
    for (uint32_t i = 0; i < len; i++) {
        tb->buf[tb->head] = data[i];
        tb->head = (tb->head + 1) % tb->cap;
    }
    tb->count += len;
    return true;
}

static bool txbuf_peek(const saturn_io_txbuf_t* tb, uint8_t* out) {
    if (tb->count == 0) return false;
    *out = tb->buf[tb->tail];
    return true;
}

static void txbuf_pop(saturn_io_txbuf_t* tb) {
    if (tb->count == 0) return;
    tb->tail = (tb->tail + 1) % tb->cap;
    tb->count--;
}

/*============================================================================
 * Internal State
 *
 * Struct definition lives in saturn_io_internal.h; this is the
 * single instance.
 *============================================================================*/

struct saturn_io_net_s s_net;

/*============================================================================
 * Modem diagnostics storage (replaces static globals in modem.h)
 *============================================================================*/

void saturn_io_modem_record_response(const char* response, int len) {
    if (len < 0) len = 0;
    if (len >= (int)sizeof(s_net.last_modem_response)) {
        len = (int)sizeof(s_net.last_modem_response) - 1;
    }
    memcpy(s_net.last_modem_response, response, (size_t)len);
    s_net.last_modem_response[len] = '\0';
    s_net.last_modem_response_len = len;
}

void saturn_io_modem_record_probe_divisor(uint16_t divisor) {
    s_net.probe_baud_divisor = divisor;
}

uint16_t saturn_io_modem_get_probe_divisor(void) {
    return s_net.probe_baud_divisor;
}

int saturn_io_last_modem_response(char* buf, int len) {
    if (!buf || len <= 0) return 0;
    int n = s_net.last_modem_response_len;
    if (n >= len) n = len - 1;
    if (n > 0) memcpy(buf, s_net.last_modem_response, (size_t)n);
    buf[n] = '\0';
    return n;
}

/*============================================================================
 * Wall-clock timeout conversion
 *
 * See Phase 1 commit message for rationale; this remains a calibrated
 * busy-wait heuristic rather than an FRT-based measurement because FRT
 * clock dividers can be changed by the game after init and invalidate
 * any cached calibration.
 *============================================================================*/

static uint32_t seconds_to_loop_iters(uint32_t secs) {
    const uint32_t iters_per_sec = 3000000UL;
    if (secs == 0) secs = 1;
    if (secs > 600) secs = 600;
    return secs * iters_per_sec;
}

/*============================================================================
 * Interrupt-Driven RX -- Saturn Hardware Setup
 *============================================================================*/

#if defined(__SATURN__)

#define SCU_REG_IMS    (*(volatile uint32_t*)0x25FE00A0)
#define SCU_REG_IST    (*(volatile uint32_t*)0x25FE00A4)
#define SCU_EXTINT12_BIT  (1u << 28)
#define SATURN_IO_IRQ_VECTOR  0x5C

static inline uint32_t sh2_get_vbr(void) {
    uint32_t vbr;
    __asm__ volatile("stc vbr, %0" : "=r"(vbr));
    return vbr;
}

static void __attribute__((interrupt_handler)) saturn_io_uart_isr(void)
{
    while (saturn_uart_rx_ready(&s_net.uart)) {
        uint8_t byte = (uint8_t)saturn_uart_reg_read(&s_net.uart,
                                                      SATURN_UART_RBR);
        if (!ringbuf_put(&s_net.ringbuf, byte)) {
            s_net.stats.irq_overflows++;
        }
    }
    SCU_REG_IST = SCU_EXTINT12_BIT;
}

static void irq_setup_vbr(void)
{
    uint32_t vbr = sh2_get_vbr();
    volatile uint32_t* vtable = (volatile uint32_t*)vbr;
    uint32_t mask;

    s_net.saved_vector = vtable[SATURN_IO_IRQ_VECTOR];
    vtable[SATURN_IO_IRQ_VECTOR] = (uint32_t)saturn_io_uart_isr;

    ringbuf_reset(&s_net.ringbuf);

    mask = SCU_REG_IMS;
    mask &= ~SCU_EXTINT12_BIT;
    SCU_REG_IMS = mask;

    saturn_uart_reg_write(&s_net.uart, SATURN_UART_IER, SATURN_UART_IER_RDA);

    s_net.irq_active = true;
}

static void irq_teardown_vbr(void)
{
    uint32_t vbr;
    volatile uint32_t* vtable;
    uint32_t mask;

    if (!s_net.irq_active) return;

    saturn_uart_reg_write(&s_net.uart, SATURN_UART_IER, 0x00);

    mask = SCU_REG_IMS;
    mask |= SCU_EXTINT12_BIT;
    SCU_REG_IMS = mask;

    vbr = sh2_get_vbr();
    vtable = (volatile uint32_t*)vbr;
    vtable[SATURN_IO_IRQ_VECTOR] = s_net.saved_vector;

    s_net.irq_active = false;
}

/* ---- XBAND profile: clock, and the retail-style IRQ path ---- */

#define VDP2_TVSTAT      (*(volatile uint16_t*)0x25F80004)
#define SCU_IMS_ABUS     (1u << 15)

/* BIOS interrupt services, as the retail driver uses them. */
#define SYS_SETUINT(v, fn) ((**(void (**)(uint32_t, void*))0x06000300u)((v), (fn)))
#define SYS_GETUINT(v)     ((**(void* (**)(uint32_t))0x06000304u)(v))
#define SYS_CHGSCUIM(a, o) ((**(void (**)(uint32_t, uint32_t))0x06000344u)((a), (o)))

uint32_t saturn_io_now_ms(void)
{
    if (s_net.config.advanced.clock_ms)
        return s_net.config.advanced.clock_ms(s_net.config.user);
    uint16_t st = VDP2_TVSTAT;
    bool vb = (st & 0x0008) != 0;
    if (vb && !s_net.clk_last_vb) s_net.clk_fields++;
    s_net.clk_last_vb = vb;
    return (st & 0x0001) ? s_net.clk_fields * 20u : (s_net.clk_fields * 50u) / 3u;
}

static uint32_t sr_raise(void)
{
    uint32_t sr, hi;
    __asm__ volatile("stc sr,%0" : "=r"(sr));
    hi = sr | 0xF0u;
    __asm__ volatile("ldc %0,sr" : : "r"(hi) : "memory");
    return sr;
}

static void sr_restore(uint32_t sr)
{
    __asm__ volatile("ldc %0,sr" : : "r"(sr) : "memory");
}

/* Called through the BIOS dispatcher (plain function, no rte).
 * Dispatches on IIR like the retail ISR. */
static void saturn_io_uart_isr_bios(void)
{
    const saturn_uart16550_t* u = &s_net.uart;
    uint32_t sr = sr_raise();
    uint8_t iir = saturn_uart_reg_read(u, SATURN_UART_IIR);
    saturn_uart_settle();

    s_net.stats.irq_count++;
    switch (iir & 0x0F) {
    case 0x0:
        s_net.irq_msr = saturn_uart_reg_read(u, SATURN_UART_MSR);
        saturn_uart_settle();
        break;
    case 0x6:
        (void)saturn_uart_reg_read(u, SATURN_UART_LSR);
        saturn_uart_settle();
        s_net.stats.line_errors++;
        break;
    case 0x4:
    case 0xC:
        for (int n = 0; n < 64 && saturn_uart_rx_ready(u); n++) {
            uint8_t byte = saturn_uart_reg_read(u, SATURN_UART_RBR);
            if (!ringbuf_put(&s_net.ringbuf, byte)) s_net.stats.irq_overflows++;
        }
        break;
    default:
        break;
    }
    sr_restore(sr);
    SCU_REG_IST = ~SCU_EXTINT12_BIT;   /* 0 clears, 1 keeps */
    SATURN_SCU_AIACK = 1;
    (void)SCU_REG_IST;
}

static void irq_setup_bios(void)
{
    uint32_t sr = sr_raise();
    saturn_uart_reg_write(&s_net.uart, SATURN_UART_IER, 0x00);
    ringbuf_reset(&s_net.ringbuf);
    s_net.saved_uint = SYS_GETUINT(SATURN_IO_IRQ_VECTOR);
    SYS_SETUINT(SATURN_IO_IRQ_VECTOR, (void*)saturn_io_uart_isr_bios);
    SCU_REG_IST = ~SCU_EXTINT12_BIT;
    SATURN_SCU_AIACK = 1;
    SYS_CHGSCUIM(~SCU_IMS_ABUS, 0);
    saturn_uart_reg_write(&s_net.uart, SATURN_UART_MCR,
        SATURN_UART_MCR_DTR | SATURN_UART_MCR_RTS | SATURN_UART_MCR_OUT2);
    saturn_uart_reg_write(&s_net.uart, SATURN_UART_IER,
        SATURN_UART_IER_RDA | SATURN_UART_IER_RLS | SATURN_UART_IER_MS);
    s_net.irq_active = true;
    s_net.irq_bios = true;
    sr_restore(sr);
}

static void irq_teardown_bios(void)
{
    uint32_t sr = sr_raise();
    saturn_uart_reg_write(&s_net.uart, SATURN_UART_IER, 0x00);
    SYS_CHGSCUIM(0xFFFFFFFFu, SCU_IMS_ABUS);
    SYS_SETUINT(SATURN_IO_IRQ_VECTOR, s_net.saved_uint);
    s_net.irq_active = false;
    s_net.irq_bios = false;
    sr_restore(sr);
}

static void irq_setup(void)
{
    if (s_net.irq_active) return;
    if (saturn_io_xband()) irq_setup_bios();
    else irq_setup_vbr();
}

static void irq_teardown(void)
{
    if (!s_net.irq_active) return;
    if (s_net.irq_bios) irq_teardown_bios();
    else irq_teardown_vbr();
}

#else /* !__SATURN__ */

uint32_t saturn_io_now_ms(void)
{
    if (s_net.config.advanced.clock_ms)
        return s_net.config.advanced.clock_ms(s_net.config.user);
    return ++s_net.clk_fields;
}

static void irq_setup(void)    { s_net.irq_active = false; }
static void irq_teardown(void) { }

#endif /* __SATURN__ */

/*============================================================================
 * Shared helpers (exposed to other TUs)
 *============================================================================*/

void saturn_io_set_state(saturn_io_state_t new_state,
                              saturn_io_status_t status)
{
    saturn_io_state_t old = s_net.state;
    if (old == new_state) return;
    s_net.state = new_state;
    if (s_net.config.on_state) {
        s_net.config.on_state(old, new_state, status, s_net.config.user);
    }
}

void saturn_io_report(const char* msg)
{
    if (s_net.config.on_status) {
        s_net.config.on_status(msg, s_net.config.user);
    }
}

/*============================================================================
 * Modem / connect internals
 *============================================================================*/

/*
 * Locate the modem UART.
 *
 * Returns SATURN_IO_OK on success, SATURN_IO_ERR_SMPC_TIMEOUT if the
 * SMPC never acknowledged the power-on (modem absent, or the machine
 * does not implement NEON/NEOFF), or SATURN_IO_ERR_NO_MODEM if power-on
 * succeeded but no 16550 answered at any known address.
 *
 * The SMPC case bails before any UART probing: on an unpowered A-bus
 * those probes only produce a confusing "no modem found" several
 * seconds later.
 */
static saturn_io_status_t detect_modem(void)
{
    int pass, i;

    for (pass = 0; pass < 2; pass++) {
        bool heard = false;

        if (pass == 0) {
            saturn_io_report("Powering on modem...");
            if (!saturn_netlink_smpc_enable()) {
                saturn_io_report("SMPC did not respond (modem absent?)");
                return SATURN_IO_ERR_SMPC_TIMEOUT;
            }
            saturn_io_report("Modem powered on");
        } else {
            saturn_io_report("Extended settle...");
            for (volatile uint32_t d = 0; d < 4000000; d++);
        }

        for (i = 0; i < saturn_io_uart_candidate_count(); i++) {
            saturn_uart16550_t probe = saturn_io_uart_candidate(i);
            saturn_uart_detect_result_t r = saturn_uart_detect_verbose(&probe);

            if (r.look != SATURN_UART_SILENT) heard = true;
            if (r.detected) {
                s_net.uart = probe;
                s_net.uart_found = true;
                saturn_io_report("Modem found");
                return SATURN_IO_OK;
            }

            if (r.look == SATURN_UART_PLAUSIBLE && r.lsr != 0x00 &&
                (r.lsr & (SATURN_UART_LSR_THRE | SATURN_UART_LSR_TEMT))) {
                s_net.uart = probe;
                if (saturn_io_modem_probe(&s_net.uart)
                        == SATURN_IO_MODEM_OK) {
                    s_net.uart_found = true;
                    saturn_io_report("Modem found (AT)");
                    return SATURN_IO_OK;
                }
            }
        }
        if (!heard) break;   /* nothing on the bus: settling longer will not help */
    }
    return SATURN_IO_ERR_NO_MODEM;
}

static saturn_io_status_t probe_and_init_modem(void)
{
    saturn_io_modem_result_t probe_result;

    saturn_io_report("Probing modem...");

    if (s_net.config.advanced.fixed_baud_divisor != 0) {
        probe_result = saturn_io_modem_probe_fixed(
            &s_net.uart, s_net.config.advanced.fixed_baud_divisor);
    } else {
        probe_result = saturn_io_modem_probe(&s_net.uart);
    }

    if (probe_result != SATURN_IO_MODEM_OK) {
        saturn_io_report("No modem response");
        return SATURN_IO_ERR_NO_RESPONSE;
    }

    s_net.stats.baud_rate = saturn_io_modem_get_probe_baud();
    saturn_io_report("Initializing modem...");

    if (saturn_io_modem_init(&s_net.uart) != SATURN_IO_MODEM_OK) {
        saturn_io_report("Modem init failed");
        return SATURN_IO_ERR_INIT_FAILED;
    }

    saturn_io_report("Modem ready");
    return SATURN_IO_OK;
}

static saturn_io_status_t do_dial(void)
{
    saturn_io_modem_result_t result;

    saturn_io_report("Dialing...");
    result = saturn_io_modem_dial(&s_net.uart,
                                       s_net.config.dial_number,
                                       s_net.dial_timeout_iters);

    switch (result) {
    case SATURN_IO_MODEM_CONNECT:
        saturn_io_modem_flush_input(&s_net.uart);
        return SATURN_IO_OK;
    case SATURN_IO_MODEM_NO_CARRIER:  saturn_io_report("No carrier"); return SATURN_IO_ERR_NO_CARRIER;
    case SATURN_IO_MODEM_BUSY:        saturn_io_report("Busy");       return SATURN_IO_ERR_BUSY;
    case SATURN_IO_MODEM_NO_DIALTONE: saturn_io_report("No dial tone"); return SATURN_IO_ERR_NO_DIALTONE;
    case SATURN_IO_MODEM_NO_ANSWER:   saturn_io_report("No answer");  return SATURN_IO_ERR_NO_ANSWER;
    case SATURN_IO_MODEM_TIMEOUT_ERR: saturn_io_report("Dial timeout"); return SATURN_IO_ERR_TIMEOUT;
    default:                              saturn_io_report("Dial failed"); return SATURN_IO_ERR_NO_CARRIER;
    }
}

static saturn_io_status_t do_answer(void)
{
    char buf[SATURN_IO_MODEM_LINE_MAX];
    saturn_io_modem_result_t result;

    saturn_io_report("Waiting for call...");

    result = saturn_io_modem_command_timeout(
        &s_net.uart, "ATS0=1", buf, sizeof(buf), s_net.dial_timeout_iters);
    if (result != SATURN_IO_MODEM_OK) {
        saturn_io_report("Auto-answer setup failed");
        return SATURN_IO_ERR_INIT_FAILED;
    }

    while (1) {
        int len = saturn_io_modem_read_line(
            &s_net.uart, buf, sizeof(buf), s_net.dial_timeout_iters);
        if (len < 0) {
            saturn_io_report("Answer timeout");
            return SATURN_IO_ERR_TIMEOUT;
        }
        if (len == 0) continue;

        saturn_io_modem_result_t r =
            saturn_io_modem_parse_response(buf);
        if (r == SATURN_IO_MODEM_CONNECT) {
            saturn_io_modem_flush_input(&s_net.uart);
            return SATURN_IO_OK;
        }
        if (r == SATURN_IO_MODEM_NO_CARRIER
                || r == SATURN_IO_MODEM_ERROR) {
            saturn_io_report("Answer failed");
            return SATURN_IO_ERR_NO_CARRIER;
        }
    }
}

static void reset_receiver(void)
{
    if (!s_net.transport) {
        saturn_uart_reg_write(&s_net.uart, SATURN_UART_FCR,
            SATURN_UART_FCR_ENABLE | SATURN_UART_FCR_RXRESET);
    }
    saturn_io_frame_init(&s_net.rx);
    ringbuf_reset(&s_net.ringbuf);
    txbuf_reset(&s_net.txbuf);
    s_net.heartbeat_ticks_remaining = s_net.heartbeat_ticks_period;
    s_net.heartbeat_rx_watchdog =
        s_net.heartbeat_ticks_period ? (s_net.heartbeat_ticks_period * 2) : 0;
}

static bool check_carrier(void)
{
    if (s_net.transport) {
        return saturn_io_transport_is_connected(s_net.transport);
    }
    uint8_t msr = saturn_uart_reg_read(&s_net.uart, SATURN_UART_MSR);
    return (msr & SATURN_UART_MSR_DCD) != 0;
}


/*============================================================================
 * XBAND profile: AT session engine glue
 *============================================================================*/

static bool rx_take(uint8_t* out)
{
    if (s_net.irq_active) {
        if (ringbuf_empty(&s_net.ringbuf)) return false;
        *out = ringbuf_get(&s_net.ringbuf);
        return true;
    }
    if (!saturn_uart_rx_ready(&s_net.uart)) return false;
    *out = saturn_uart_reg_read(&s_net.uart, SATURN_UART_RBR);
    return true;
}

/* Next application byte, after the modem layer has had its pick. */
static bool rx_take_app(uint8_t* out)
{
    while (rx_take(out)) {
        if (!s_net.at.lf_pending) return true;
        if (!saturn_io_at_feed(&s_net.at, *out, 0)) return true;
    }
    return false;
}

static void at_send(void* user, const char* text)
{
    (void)user;
    saturn_uart_puts(&s_net.uart, text);
}

static int at_carrier(void* user)
{
    (void)user;
    return saturn_uart_dcd(&s_net.uart) ? 1 : 0;
}

/*============================================================================
 * Detection: one step implementation for the blocking and polled paths
 *============================================================================*/

void saturn_io_detect_begin(saturn_io_detect_t* d, uint32_t power_on_ms,
                            const saturn_io_uart_addr_t* extra, int extra_count)
{
    memset(d, 0, sizeof(*d));
    d->extra_uart_addrs = extra;
    d->extra_uart_addr_count = (extra && extra_count > 0) ? extra_count : 0;
    d->start_ms = power_on_ms;
}

saturn_io_detect_result_t saturn_io_detect_step(saturn_io_detect_t* d, uint32_t now_ms)
{
    if (d->found) return SATURN_IO_DETECT_PRESENT;
    for (int i = 0; i <= d->extra_uart_addr_count; i++) {
        saturn_uart16550_t probe = window_at(d->extra_uart_addrs, i);
        saturn_uart_look_t look = saturn_uart_look(&probe);
        if (look == SATURN_UART_SILENT) continue;
        d->heard = true;
        if (look == SATURN_UART_PLAUSIBLE && saturn_uart_scratch_test(&probe)) {
            d->found = true;
            d->addr.base = probe.base;
            d->addr.stride = probe.stride;
            return SATURN_IO_DETECT_PRESENT;
        }
    }
    uint32_t waited = now_ms - d->start_ms;
    if (waited >= SATURN_IO_DETECT_MS || (!d->heard && waited >= SATURN_IO_ABSENT_MS))
        return SATURN_IO_DETECT_ABSENT;
    return SATURN_IO_DETECT_PENDING;
}

bool saturn_io_detect_power_on(saturn_io_detect_t* d, uint32_t now_ms)
{
    if (saturn_io_detect_step(d, now_ms) == SATURN_IO_DETECT_PRESENT) return true;
    if (!saturn_netlink_smpc_enable_retail()) return false;
    saturn_io_detect_begin(d, now_ms, d->extra_uart_addrs, d->extra_uart_addr_count);
    return true;
}

void saturn_io_detect_begin_cfg(saturn_io_detect_t* d, uint32_t power_on_ms)
{
    saturn_io_detect_begin(d, power_on_ms, s_net.config.advanced.extra_uart_addrs,
                           s_net.config.advanced.extra_uart_addr_count);
}

void saturn_io_detect_adopt(const saturn_io_uart_addr_t* addr)
{
    memset(&s_net.uart, 0, sizeof(s_net.uart));
    s_net.uart.base = addr->base;
    s_net.uart.stride = addr->stride;
    s_net.uart_found = true;
}

/* One scan of the configured windows; caches the UART if one passes. */
bool saturn_io_detect_once(void)
{
    saturn_io_detect_t d;
    saturn_io_detect_begin_cfg(&d, 0);
    if (saturn_io_detect_step(&d, 0) != SATURN_IO_DETECT_PRESENT) return false;
    saturn_io_detect_adopt(&d.addr);
    return true;
}

/* After power-on: poll the step on the library clock until it decides. */
static bool detect_after_power_on(void)
{
    saturn_io_detect_t d;
    saturn_io_detect_result_t r;
    saturn_io_detect_begin_cfg(&d, saturn_io_now_ms());
    while ((r = saturn_io_detect_step(&d, saturn_io_now_ms())) == SATURN_IO_DETECT_PENDING) {}
    if (r != SATURN_IO_DETECT_PRESENT) return false;
    saturn_io_detect_adopt(&d.addr);
    return true;
}

/*
 * Returns SATURN_IO_OK, SATURN_IO_ERR_SMPC_TIMEOUT (SMPC never
 * acknowledged; no UART access was made) or SATURN_IO_ERR_NO_MODEM.
 */
static saturn_io_status_t xb_detect_modem(void)
{
    saturn_io_report("Powering on modem...");
    if (!saturn_netlink_smpc_enable_retail()) {
        saturn_io_report("SMPC did not respond (modem absent?)");
        return SATURN_IO_ERR_SMPC_TIMEOUT;
    }
    if (!detect_after_power_on()) return SATURN_IO_ERR_NO_MODEM;
    saturn_io_report("Modem found");
    return SATURN_IO_OK;
}

void saturn_io_session_begin(uint16_t divisor)
{
    saturn_io_at_params_t p;
    saturn_io_at_io_t io = { at_send, at_carrier, 0 };

    s_net.uart.retail_quirk = 1;
    saturn_uart_init_retail(&s_net.uart, divisor);
    s_net.stats.baud_rate = 1843200UL / (16UL * (divisor ? divisor : SATURN_UART_DIVISOR_RETAIL));
    if (s_net.config.advanced.use_irq) irq_setup();

    memset(&p, 0, sizeof(p));
    p.role = (s_net.config.mode == SATURN_IO_MODE_DIAL) ? SATURN_IO_AT_ROLE_DIAL
                                                        : SATURN_IO_AT_ROLE_WAIT;
    p.number = s_net.config.dial_number;
    if (p.number && !p.number[0]) p.number = 0;
    p.init = s_net.config.advanced.init_string;
    p.timeout_ms = s_net.config.dial_timeout_secs * 1000u;
    saturn_io_at_start(&s_net.at, &p, &io, saturn_io_now_ms());
}

static void report_at_state(saturn_io_at_state_t st)
{
    switch (st) {
    case SATURN_IO_AT_RESYNC_AT:  saturn_io_report("Modem: at");          break;
    case SATURN_IO_AT_RESYNC_ESC: saturn_io_report("Modem: +++");         break;
    case SATURN_IO_AT_INIT:       saturn_io_report("Initializing modem..."); break;
    case SATURN_IO_AT_CALLING:    saturn_io_report(s_net.at.p.role == SATURN_IO_AT_ROLE_DIAL
                                                   ? "Dialing..." : "Waiting for call..."); break;
    case SATURN_IO_AT_WAIT_RING:  saturn_io_report("Waiting for RING..."); break;
    case SATURN_IO_AT_ANSWERING:  saturn_io_report("RING: answering");    break;
    case SATURN_IO_AT_HANGUP_ATH: saturn_io_report("Hanging up...");      break;
    default: break;
    }
}

/* One non-blocking pass: feed what has arrived, then advance timers. */
saturn_io_at_state_t saturn_io_session_pump(void)
{
    saturn_io_at_state_t before = s_net.at.state;
    uint8_t b;
    int n = 0;
    uint32_t t = saturn_io_now_ms();

    while (n < 64 && saturn_io_at_busy(&s_net.at) && rx_take(&b)) {
        saturn_io_at_feed(&s_net.at, b, t);
        n++;
    }
    saturn_io_at_step(&s_net.at, saturn_io_now_ms());
    if (s_net.at.state != before) {
        report_at_state(s_net.at.state);
        if (s_net.at.last_result[0]) {
            saturn_io_modem_record_response(s_net.at.last_result,
                                            (int)strlen(s_net.at.last_result));
        }
    }
    return s_net.at.state;
}

static saturn_io_at_state_t session_run(void)
{
    while (saturn_io_at_busy(&s_net.at)) saturn_io_session_pump();
    return s_net.at.state;
}

saturn_io_status_t saturn_io_session_status(void)
{
    switch (s_net.at.state) {
    case SATURN_IO_AT_ONLINE:
    case SATURN_IO_AT_HUNG_UP:   return SATURN_IO_OK;
    case SATURN_IO_AT_FAILED:    break;
    default:                     return SATURN_IO_ERR_INTERNAL;
    }
    switch (s_net.at.error) {
    case SATURN_IO_AT_ERR_NO_RESPONSE: return SATURN_IO_ERR_NO_RESPONSE;
    case SATURN_IO_AT_ERR_INIT:        return SATURN_IO_ERR_INIT_FAILED;
    case SATURN_IO_AT_ERR_BUSY:        return SATURN_IO_ERR_BUSY;
    case SATURN_IO_AT_ERR_NO_DIALTONE: return SATURN_IO_ERR_NO_DIALTONE;
    case SATURN_IO_AT_ERR_NO_ANSWER:   return SATURN_IO_ERR_NO_ANSWER;
    case SATURN_IO_AT_ERR_TIMEOUT:     return SATURN_IO_ERR_TIMEOUT;
    default:                           return SATURN_IO_ERR_NO_CARRIER;
    }
}

static void xb_reset_receiver(void)
{
    saturn_io_frame_init(&s_net.rx);
    txbuf_reset(&s_net.txbuf);
    s_net.heartbeat_ticks_remaining = s_net.heartbeat_ticks_period;
    s_net.heartbeat_rx_watchdog =
        s_net.heartbeat_ticks_period ? (s_net.heartbeat_ticks_period * 2) : 0;
}

void saturn_io_session_online(void)
{
    xb_reset_receiver();
    s_net.reconnect_attempts = 0;
    saturn_io_report(saturn_uart_dcd(&s_net.uart) ? "Connected (DCD up)"
                                                  : "Connected (DCD down)");
}

/* Dial or wait. Without a pinned divisor, retries at other rates if the
 * modem never answers the resync. */
static saturn_io_status_t xb_run_call(void)
{
    static const uint16_t fallback[] = { 0, SATURN_IO_MODEM_BAUD_9600,
                                         SATURN_IO_MODEM_BAUD_19200 };
    uint16_t fixed = s_net.config.advanced.fixed_baud_divisor;
    int tries = fixed ? 1 : (int)(sizeof(fallback) / sizeof(fallback[0]));

    for (int i = 0; i < tries; i++) {
        saturn_io_session_begin(fixed ? fixed : fallback[i]);
        session_run();
        if (s_net.at.state == SATURN_IO_AT_ONLINE) return SATURN_IO_OK;
        if (s_net.at.error != SATURN_IO_AT_ERR_NO_RESPONSE) break;
        irq_teardown();
    }
    if (s_net.at.state != SATURN_IO_AT_ONLINE) irq_teardown();
    saturn_io_report(saturn_io_at_error_name(s_net.at.error));
    return saturn_io_session_status();
}

static void xb_hang_up(void)
{
    saturn_io_at_hangup(&s_net.at, saturn_io_now_ms());
    session_run();
    if (s_net.at.state == SATURN_IO_AT_HUNG_UP) {
        saturn_io_report(s_net.at.dcd_dropped ? "Hung up (DCD dropped)"
                                              : "Hung up (DCD still up)");
    } else {
        saturn_io_report("Hang-up: modem did not answer");
    }
}

static saturn_io_status_t xb_reconnect_internal(void)
{
    saturn_io_status_t status;

    saturn_io_set_state(SATURN_IO_STATE_RECONNECTING,
                             SATURN_IO_ERR_CARRIER_LOST);

    xb_hang_up();
    irq_teardown();

    saturn_io_report("Re-dialing...");
    status = xb_run_call();
    if (status != SATURN_IO_OK) return status;

    saturn_io_session_online();
    s_net.stats.reconnections++;
    saturn_io_report("Reconnected");
    return SATURN_IO_OK;
}

static saturn_io_status_t do_reconnect_internal(void)
{
    char buf[SATURN_IO_MODEM_LINE_MAX];
    saturn_io_status_t status;

    /* Transport-driven sessions don't support full reconnect (we don't
     * know how to re-open the underlying transport). Surface a clear
     * error to the caller. */
    if (s_net.transport) return SATURN_IO_ERR_INVALID_CONFIG;
    if (saturn_io_xband()) return xb_reconnect_internal();

    saturn_io_set_state(SATURN_IO_STATE_RECONNECTING,
                             SATURN_IO_ERR_CARRIER_LOST);

    irq_teardown();

    saturn_io_report("Escape to command...");
    saturn_io_modem_escape_to_command(&s_net.uart);

    saturn_io_report("Hanging up...");
    saturn_io_modem_command(&s_net.uart, "ATH0", buf, sizeof(buf));

    status = probe_and_init_modem();
    if (status != SATURN_IO_OK) return status;

    saturn_io_report("Re-dialing...");
    if (s_net.config.mode == SATURN_IO_MODE_DIAL) {
        status = do_dial();
    } else {
        status = do_answer();
    }
    if (status != SATURN_IO_OK) return status;

    reset_receiver();

    if (s_net.config.advanced.use_irq) {
        irq_setup();
    }

    s_net.stats.reconnections++;
    saturn_io_report("Reconnected");
    return SATURN_IO_OK;
}

/*============================================================================
 * TX paths
 *
 * Centralizes the "send N bytes" operation so saturn_io_send,
 * the async connect path (Phase 3), and the heartbeat emitter can
 * share the same TX-buffer vs. direct-write choice.
 *============================================================================*/

static bool direct_putc(uint8_t byte)
{
    if (s_net.transport) {
        uint8_t b = byte;
        return saturn_io_transport_send(s_net.transport, &b, 1) == 1;
    }
    return saturn_uart_putc(&s_net.uart, byte);
}

static bool tx_write_direct(const uint8_t* data, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++) {
        if (!direct_putc(data[i])) return false;
    }
    return true;
}

static bool tx_enqueue(const uint8_t* data, uint32_t len)
{
    if (!txbuf_push(&s_net.txbuf, data, len)) return false;
    if (s_net.txbuf.count > s_net.stats.tx_buffer_peak) {
        s_net.stats.tx_buffer_peak = s_net.txbuf.count;
    }
    return true;
}

static void tx_drain(void)
{
    if (!s_net.txbuf_enabled) return;

    uint8_t byte;
    while (txbuf_peek(&s_net.txbuf, &byte)) {
        if (s_net.transport) {
            int sent = saturn_io_transport_send(s_net.transport, &byte, 1);
            if (sent != 1) return;
        } else {
            if (!saturn_uart_tx_ready(&s_net.uart)) return;
            if (!saturn_uart_putc(&s_net.uart, byte)) return;
        }
        txbuf_pop(&s_net.txbuf);
    }
}

/*============================================================================
 * Heartbeat
 *
 * Emits a single-byte frame (payload 0x00) at the configured interval.
 * The emitter is driven from poll(), so it runs at the game's poll rate;
 * heartbeat_secs is interpreted as "seconds at 60 Hz poll".
 *============================================================================*/

static void heartbeat_emit(void)
{
    /* [LEN_HI=0][LEN_LO=1][payload=0x00] */
    uint8_t wire[3] = { 0x00, 0x01, 0x00 };

    if (s_net.txbuf_enabled) {
        if (txbuf_free(&s_net.txbuf) >= 3 && tx_enqueue(wire, 3)) {
            s_net.stats.bytes_sent += 3;
            s_net.stats.frames_sent++;
            s_net.stats.heartbeats_sent++;
        } else {
            s_net.stats.tx_frames_dropped++;
        }
    } else {
        if (tx_write_direct(wire, 3)) {
            s_net.stats.bytes_sent += 3;
            s_net.stats.frames_sent++;
            s_net.stats.heartbeats_sent++;
        }
    }
}

/*============================================================================
 * Public API -- Init / Connect
 *============================================================================*/

saturn_io_status_t saturn_io_init(const saturn_io_config_t* config)
{
    if (s_net.initialized) {
        return SATURN_IO_ERR_ALREADY_INIT;
    }

    if (!config || !config->on_frame) {
        return SATURN_IO_ERR_INVALID_CONFIG;
    }

    /* Reject placeholder dial_number when using the default UART
     * transport and dial mode. Transport override skips dial entirely,
     * as does answer mode. */
    if (!config->transport && config->mode == SATURN_IO_MODE_DIAL) {
        const char* n = config->dial_number;
        if (n == 0 || n[0] == '\0' || strcmp(n, "0000000") == 0) {
            return SATURN_IO_ERR_INVALID_CONFIG;
        }
    }

    uint32_t tx_cap = config->advanced.tx_buffer_size;
    if (tx_cap > SATURN_IO_TX_BUFFER_MAX) {
        tx_cap = SATURN_IO_TX_BUFFER_MAX;
    }

    memset(&s_net, 0, sizeof(s_net));
    s_net.config = *config;
    s_net.state = SATURN_IO_STATE_IDLE;
    s_net.initialized = true;
    s_net.transport = config->transport;

    s_net.dial_timeout_iters =
        seconds_to_loop_iters(config->dial_timeout_secs);

    s_net.txbuf_enabled = (tx_cap > 0);
    s_net.txbuf.cap = tx_cap ? tx_cap : 1;  /* avoid div-by-zero */

    /* Heartbeat tick period measured in poll() invocations. Games that
     * poll at 60 Hz get actual seconds; off-rate callers scale to
     * their own poll frequency. */
    s_net.heartbeat_ticks_period = config->advanced.heartbeat_secs * 60;
    s_net.heartbeat_ticks_remaining = s_net.heartbeat_ticks_period;
    s_net.heartbeat_rx_watchdog =
        s_net.heartbeat_ticks_period ? (s_net.heartbeat_ticks_period * 2) : 0;

    saturn_io_frame_init(&s_net.rx);

    return SATURN_IO_OK;
}

static saturn_io_status_t connect_via_transport(void)
{
    reset_receiver();
    s_net.reconnect_attempts = 0;
    saturn_io_set_state(SATURN_IO_STATE_CONNECTED, SATURN_IO_OK);
    saturn_io_report("Connected via transport");
    return SATURN_IO_OK;
}

static saturn_io_status_t xb_connect(void)
{
    saturn_io_status_t status;

    saturn_io_set_state(SATURN_IO_STATE_DETECTING, SATURN_IO_OK);

    if (!s_net.uart_found) {
        status = xb_detect_modem();
        if (status != SATURN_IO_OK) {
            saturn_io_set_state(SATURN_IO_STATE_ERROR, status);
            return status;
        }
    }

    saturn_io_set_state(SATURN_IO_STATE_CONNECTING, SATURN_IO_OK);
    status = xb_run_call();
    if (status != SATURN_IO_OK) {
        saturn_io_set_state(status == SATURN_IO_ERR_NO_RESPONSE ||
                            status == SATURN_IO_ERR_INIT_FAILED
                                ? SATURN_IO_STATE_ERROR : SATURN_IO_STATE_DISCONNECTED,
                            status);
        return status;
    }

    saturn_io_session_online();
    saturn_io_set_state(SATURN_IO_STATE_CONNECTED, SATURN_IO_OK);
    return SATURN_IO_OK;
}

saturn_io_status_t saturn_io_connect(void)
{
    saturn_io_status_t status;

    if (!s_net.initialized) {
        return SATURN_IO_ERR_INVALID_CONFIG;
    }

    if (s_net.transport) {
        return connect_via_transport();
    }
    if (saturn_io_xband()) return xb_connect();

    saturn_io_set_state(SATURN_IO_STATE_DETECTING, SATURN_IO_OK);

    if (!s_net.uart_found) {
        status = detect_modem();
        if (status != SATURN_IO_OK) {
            saturn_io_set_state(SATURN_IO_STATE_ERROR, status);
            return status;
        }
    }

    saturn_io_set_state(SATURN_IO_STATE_PROBING, SATURN_IO_OK);

    status = probe_and_init_modem();
    if (status != SATURN_IO_OK) {
        saturn_io_set_state(SATURN_IO_STATE_ERROR, status);
        return status;
    }

    saturn_io_set_state(SATURN_IO_STATE_CONNECTING, SATURN_IO_OK);

    if (s_net.config.mode == SATURN_IO_MODE_DIAL) {
        status = do_dial();
    } else {
        status = do_answer();
    }

    if (status != SATURN_IO_OK) {
        saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED, status);
        return status;
    }

    reset_receiver();
    s_net.reconnect_attempts = 0;

    if (s_net.config.advanced.use_irq) {
        irq_setup();
        if (s_net.irq_active) {
            saturn_io_report("IRQ receive enabled");
        }
    }

    saturn_io_set_state(SATURN_IO_STATE_CONNECTED, SATURN_IO_OK);
    saturn_io_report("Connected");

    return SATURN_IO_OK;
}

/*============================================================================
 * Public API -- Poll / Send
 *============================================================================*/

saturn_io_status_t saturn_io_poll(void)
{
    int bytes_read = 0;
    uint16_t frames_read = 0;

    if (!s_net.initialized) return SATURN_IO_OK;

    s_net.stats.polls++;

    /* Drain any pending TX before other work. */
    if (s_net.txbuf_enabled) tx_drain();

    /* Check connection health */
    if (s_net.state == SATURN_IO_STATE_CONNECTED &&
        s_net.config.advanced.monitor_dcd)
    {
        if (!check_carrier()) {
            s_net.stats.carrier_losses++;
            saturn_io_report("Carrier lost");

            if (s_net.config.advanced.auto_reconnect && !s_net.transport) {
                int max = s_net.config.advanced.max_reconnect_attempts;
                if (max == 0 || s_net.reconnect_attempts < max) {
                    s_net.reconnect_attempts++;
                    saturn_io_status_t rs = do_reconnect_internal();
                    if (rs == SATURN_IO_OK) {
                        s_net.reconnect_attempts = 0;
                        saturn_io_set_state(SATURN_IO_STATE_CONNECTED,
                                                 SATURN_IO_OK);
                        return SATURN_IO_OK;
                    }
                }
                saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED,
                                         SATURN_IO_ERR_CARRIER_LOST);
                return SATURN_IO_ERR_CARRIER_LOST;
            }

            saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED,
                                     SATURN_IO_ERR_CARRIER_LOST);
            return SATURN_IO_ERR_CARRIER_LOST;
        }
    }

    /* Read bytes and feed to frame receiver.
     *
     * Three paths, same frame processing:
     *   transport override: read from the caller-supplied transport.
     *   use_irq=true:       ISR already buffered bytes -> drain ring buffer.
     *   use_irq=false:      poll UART registers directly (original behavior).
     */
    if (s_net.state == SATURN_IO_STATE_CONNECTED) {
        uint16_t byte_limit  = s_net.config.advanced.max_bytes_per_poll;
        uint16_t frame_limit = s_net.config.advanced.max_frames_per_poll;

        if (s_net.transport) {
            while (saturn_io_transport_rx_ready(s_net.transport)) {
                uint8_t byte = saturn_io_transport_rx_byte(s_net.transport);
                s_net.stats.bytes_received++;
                bytes_read++;

                if (saturn_io_frame_feed(&s_net.rx, byte)) {
                    s_net.stats.frames_received++;
                    frames_read++;
                    s_net.config.on_frame(s_net.rx.buf,
                                           s_net.rx.payload_len,
                                           s_net.config.user);
                    if (frame_limit > 0 && frames_read >= frame_limit) break;
                }

                if (byte_limit > 0 && bytes_read >= byte_limit) break;
            }
        } else if (saturn_io_xband()) {
            uint8_t byte;
            while (rx_take_app(&byte)) {
                s_net.stats.bytes_received++;
                bytes_read++;

                if (saturn_io_frame_feed(&s_net.rx, byte)) {
                    s_net.stats.frames_received++;
                    frames_read++;
                    s_net.config.on_frame(s_net.rx.buf,
                                           s_net.rx.payload_len,
                                           s_net.config.user);
                    if (frame_limit > 0 && frames_read >= frame_limit) break;
                }

                if (byte_limit > 0 && bytes_read >= byte_limit) break;
            }
        } else if (s_net.irq_active) {
            while (!ringbuf_empty(&s_net.ringbuf)) {
                uint8_t byte = ringbuf_get(&s_net.ringbuf);
                s_net.stats.bytes_received++;
                bytes_read++;

                if (saturn_io_frame_feed(&s_net.rx, byte)) {
                    s_net.stats.frames_received++;
                    frames_read++;
                    s_net.config.on_frame(s_net.rx.buf,
                                           s_net.rx.payload_len,
                                           s_net.config.user);
                    if (frame_limit > 0 && frames_read >= frame_limit) break;
                }

                if (byte_limit > 0 && bytes_read >= byte_limit) break;
            }
        } else {
            while (saturn_uart_rx_ready(&s_net.uart)) {
                uint8_t byte = (uint8_t)saturn_uart_reg_read(&s_net.uart,
                                                              SATURN_UART_RBR);
                s_net.stats.bytes_received++;
                bytes_read++;

                if (saturn_io_frame_feed(&s_net.rx, byte)) {
                    s_net.stats.frames_received++;
                    frames_read++;
                    s_net.config.on_frame(s_net.rx.buf,
                                           s_net.rx.payload_len,
                                           s_net.config.user);
                    if (frame_limit > 0 && frames_read >= frame_limit) break;
                }

                if (byte_limit > 0 && bytes_read >= byte_limit) break;
            }
        }

        /* Heartbeat book-keeping. */
        if (s_net.heartbeat_ticks_period != 0) {
            if (bytes_read > 0) {
                s_net.heartbeat_rx_watchdog = s_net.heartbeat_ticks_period * 2;
            } else if (s_net.heartbeat_rx_watchdog > 0) {
                if (--s_net.heartbeat_rx_watchdog == 0) {
                    saturn_io_report("Heartbeat watchdog");
                    saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED,
                                             SATURN_IO_ERR_TIMEOUT);
                    return SATURN_IO_ERR_TIMEOUT;
                }
            }

            if (s_net.heartbeat_ticks_remaining > 0) {
                if (--s_net.heartbeat_ticks_remaining == 0) {
                    heartbeat_emit();
                    s_net.heartbeat_ticks_remaining =
                        s_net.heartbeat_ticks_period;
                }
            }
        }

        s_net.stats.connected_frames++;
    }

    return SATURN_IO_OK;
}

saturn_io_status_t saturn_io_send(const uint8_t* payload, uint16_t len)
{
    if (s_net.state != SATURN_IO_STATE_CONNECTED) {
        return SATURN_IO_ERR_NOT_CONNECTED;
    }

    if (!payload || len == 0 || len > SATURN_IO_MAX_PAYLOAD) {
        return SATURN_IO_ERR_SEND_FAILED;
    }

    uint8_t hdr[2];
    hdr[0] = (uint8_t)(len >> 8);
    hdr[1] = (uint8_t)(len & 0xFF);

    if (s_net.txbuf_enabled) {
        /* Buffered path: atomic enqueue of header + payload. Return
         * WOULDBLOCK if either part can't fit (don't split). */
        if (txbuf_free(&s_net.txbuf) < (uint32_t)(2 + len)) {
            s_net.stats.tx_frames_dropped++;
            return SATURN_IO_ERR_WOULDBLOCK;
        }
        if (!tx_enqueue(hdr, 2) || !tx_enqueue(payload, len)) {
            s_net.stats.tx_frames_dropped++;
            return SATURN_IO_ERR_WOULDBLOCK;
        }
        s_net.stats.bytes_sent += 2 + len;
        s_net.stats.frames_sent++;
        return SATURN_IO_OK;
    }

    if (!tx_write_direct(hdr, 2) || !tx_write_direct(payload, len)) {
        return SATURN_IO_ERR_SEND_FAILED;
    }

    s_net.stats.bytes_sent += 2 + len;
    s_net.stats.frames_sent++;

    return SATURN_IO_OK;
}

int saturn_io_read_raw(uint8_t* buf, int max)
{
    int n = 0;
    if ((s_net.state != SATURN_IO_STATE_CONNECTED && !s_net.uart_open) || !buf) return 0;
    if (s_net.transport) {
        while (n < max && saturn_io_transport_rx_ready(s_net.transport))
            buf[n++] = saturn_io_transport_rx_byte(s_net.transport);
    } else {
        while (n < max && rx_take_app(&buf[n])) n++;
    }
    s_net.stats.bytes_received += (uint32_t)n;
    return n;
}

int saturn_io_write_raw(const uint8_t* buf, int len)
{
    if ((s_net.state != SATURN_IO_STATE_CONNECTED && !s_net.uart_open) || !buf || len <= 0) return 0;
    for (int i = 0; i < len; i++) {
        if (!direct_putc(buf[i])) {
            s_net.stats.bytes_sent += (uint32_t)i;
            return i;
        }
    }
    s_net.stats.bytes_sent += (uint32_t)len;
    return len;
}

int saturn_io_modem_dcd(void)
{
    if (s_net.transport || !s_net.uart_found) return -1;
    return saturn_uart_dcd(&s_net.uart) ? 1 : 0;
}

const saturn_io_at_t* saturn_io_get_at(void)
{
    return &s_net.at;
}

saturn_io_status_t saturn_io_disconnect(void)
{
    char buf[SATURN_IO_MODEM_LINE_MAX];

    if (!s_net.initialized) return SATURN_IO_OK;

    if (saturn_io_xband()) {
        if (s_net.state == SATURN_IO_STATE_CONNECTED && !s_net.transport) xb_hang_up();
        irq_teardown();
        saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED, SATURN_IO_OK);
        return SATURN_IO_OK;
    }

    irq_teardown();

    if (s_net.state == SATURN_IO_STATE_CONNECTED && !s_net.transport) {
        saturn_io_modem_escape_to_command(&s_net.uart);
        saturn_io_modem_command(&s_net.uart, "ATH0", buf, sizeof(buf));
    }

    saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED, SATURN_IO_OK);
    return SATURN_IO_OK;
}

void saturn_io_shutdown(void)
{
    if (!s_net.initialized) return;

    saturn_io_disconnect();

    /* Power off the modem only when using the default UART transport.
     * Best-effort: if SMPC is unresponsive the call returns false after
     * its bounded wait instead of hanging shutdown, and there is nothing
     * useful to do about it here. */
    if (!s_net.transport) {
        (void)saturn_netlink_smpc_disable();
    }

    s_net.initialized = false;
    s_net.uart_found = false;
    s_net.uart_open = false;
    saturn_io_set_state(SATURN_IO_STATE_IDLE, SATURN_IO_OK);
}

saturn_io_status_t saturn_io_handover(void)
{
    if (!s_net.initialized || s_net.state != SATURN_IO_STATE_CONNECTED)
        return SATURN_IO_ERR_NOT_CONNECTED;
    saturn_io_release();
    return SATURN_IO_OK;
}

void saturn_io_release(void)
{
    if (!s_net.initialized) return;
    irq_teardown();
    if (!s_net.transport && s_net.uart_found)
        saturn_uart_reg_write(&s_net.uart, SATURN_UART_IER, 0x00);

    s_net.initialized = false;
    s_net.uart_found = false;
    s_net.uart_open = false;
    s_net.state = SATURN_IO_STATE_IDLE;
}

saturn_io_status_t saturn_io_open(void)
{
    return saturn_io_open_at(0);
}

saturn_io_status_t saturn_io_open_at(const saturn_io_uart_addr_t* addr)
{
    uint16_t div;

    if (!s_net.initialized || s_net.transport || !saturn_io_xband())
        return SATURN_IO_ERR_INVALID_CONFIG;
    if (addr) saturn_io_detect_adopt(addr);
    /* A modem left powered by the previous program may be holding a call: no NEOFF then. */
    if (!s_net.uart_found && !saturn_io_detect_once()) {
        saturn_io_status_t st = xb_detect_modem();
        if (st != SATURN_IO_OK) return st;
    }
    div = s_net.config.advanced.fixed_baud_divisor;
    s_net.uart.retail_quirk = 1;
    saturn_uart_init_retail(&s_net.uart, div);
    s_net.stats.baud_rate = 1843200UL / (16UL * (div ? div : SATURN_UART_DIVISOR_RETAIL));
    s_net.uart_open = true;
    return SATURN_IO_OK;
}

saturn_io_status_t saturn_io_online(void)
{
    saturn_io_at_io_t io = { at_send, at_carrier, 0 };

    if (!s_net.initialized || !s_net.uart_open) return SATURN_IO_ERR_INVALID_CONFIG;
    memset(&s_net.at, 0, sizeof(s_net.at));
    s_net.at.io = io;
    s_net.at.state = SATURN_IO_AT_ONLINE;
    saturn_io_session_online();
    saturn_io_set_state(SATURN_IO_STATE_CONNECTED, SATURN_IO_OK);
    return SATURN_IO_OK;
}

/*============================================================================
 * State & Statistics
 *============================================================================*/

saturn_io_state_t saturn_io_get_state(void)   { return s_net.state; }
bool saturn_io_is_connected(void)                 { return s_net.state == SATURN_IO_STATE_CONNECTED; }

bool saturn_io_is_modem_present(void)
{
    /* A transport override means there is no modem in the path at all. */
    if (s_net.transport) return false;

    /* Fast negative: if SMPC never reports idle, the NetLink power
     * commands cannot be issued and the A-bus modem window is not worth
     * touching. Costs one bounded SF wait and no UART access. */
    if (!saturn_smpc_responding()) return false;

    /* Already located (earlier presence check or connect): re-verify
     * that address only, and skip the power cycle. */
    if (s_net.uart_found) {
        return saturn_uart_detect(&s_net.uart);
    }

    if (saturn_io_xband()) {
        if (!saturn_netlink_smpc_enable_retail()) return false;
        return detect_after_power_on();
    }

    if (!saturn_netlink_smpc_enable()) return false;

    /* Caches the UART so a following connect() skips detection. */
    return saturn_io_detect_once();
}

saturn_io_stats_t saturn_io_get_stats(void)   { return s_net.stats; }

void saturn_io_reset_stats(void)
{
    uint32_t baud = s_net.stats.baud_rate;
    memset(&s_net.stats, 0, sizeof(s_net.stats));
    s_net.stats.baud_rate = baud;
}

const char* saturn_io_state_name(saturn_io_state_t state)
{
    switch (state) {
    case SATURN_IO_STATE_IDLE:          return "Idle";
    case SATURN_IO_STATE_DETECTING:     return "Detecting";
    case SATURN_IO_STATE_PROBING:       return "Probing";
    case SATURN_IO_STATE_CONNECTING:    return "Connecting";
    case SATURN_IO_STATE_CONNECTED:     return "Connected";
    case SATURN_IO_STATE_DISCONNECTED:  return "Disconnected";
    case SATURN_IO_STATE_RECONNECTING:  return "Reconnecting";
    case SATURN_IO_STATE_ERROR:         return "Error";
    default:                                return "Unknown";
    }
}

uint16_t saturn_io_irq_pending(void)
{
    if (!s_net.irq_active) return 0;
    return ringbuf_count(&s_net.ringbuf);
}

const char* saturn_io_status_name(saturn_io_status_t status)
{
    switch (status) {
    case SATURN_IO_OK:                  return "OK";
    case SATURN_IO_ERR_NO_MODEM:        return "No modem found";
    case SATURN_IO_ERR_NO_RESPONSE:     return "Modem not responding";
    case SATURN_IO_ERR_INIT_FAILED:     return "Modem init failed";
    case SATURN_IO_ERR_NO_CARRIER:      return "No carrier";
    case SATURN_IO_ERR_BUSY:            return "Busy";
    case SATURN_IO_ERR_NO_DIALTONE:     return "No dial tone";
    case SATURN_IO_ERR_NO_ANSWER:       return "No answer";
    case SATURN_IO_ERR_TIMEOUT:         return "Timeout";
    case SATURN_IO_ERR_CARRIER_LOST:    return "Carrier lost";
    case SATURN_IO_ERR_NOT_CONNECTED:   return "Not connected";
    case SATURN_IO_ERR_SEND_FAILED:     return "Send failed";
    case SATURN_IO_ERR_INVALID_CONFIG:  return "Invalid config";
    case SATURN_IO_ERR_ALREADY_INIT:    return "Already initialized";
    case SATURN_IO_ERR_WOULDBLOCK:      return "Would block (TX full)";
    case SATURN_IO_ERR_INTERNAL:        return "Internal error";
    case SATURN_IO_ERR_SMPC_TIMEOUT:    return "SMPC did not respond";
    default:                                return "Unknown error";
    }
}

/*============================================================================
 * Advanced / Low-Level Access
 *============================================================================*/

const saturn_uart16550_t* saturn_io_get_uart(void)
{
    if (!s_net.initialized || !s_net.uart_found || s_net.transport) return 0;
    return &s_net.uart;
}

saturn_io_status_t saturn_io_reconnect(void)
{
    if (!s_net.initialized) return SATURN_IO_ERR_INVALID_CONFIG;
    if (s_net.transport)    return SATURN_IO_ERR_INVALID_CONFIG;

    saturn_io_status_t status = do_reconnect_internal();
    if (status == SATURN_IO_OK) {
        s_net.reconnect_attempts = 0;
        saturn_io_set_state(SATURN_IO_STATE_CONNECTED, SATURN_IO_OK);
    } else {
        saturn_io_set_state(SATURN_IO_STATE_DISCONNECTED, status);
    }
    return status;
}

saturn_io_status_t saturn_io_at_command(const char* cmd,
                                                char* response, int buf_len)
{
    if (!s_net.initialized || !s_net.uart_found) {
        return SATURN_IO_ERR_INVALID_CONFIG;
    }
    if (s_net.state == SATURN_IO_STATE_CONNECTED) {
        return SATURN_IO_ERR_NOT_CONNECTED;
    }

    saturn_io_modem_result_t r =
        saturn_io_modem_command(&s_net.uart, cmd, response, buf_len);
    return (r == SATURN_IO_MODEM_OK)
                ? SATURN_IO_OK
                : SATURN_IO_ERR_NO_RESPONSE;
}

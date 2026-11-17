/**
 * saturn_io_internal.h -- shared internal helpers
 *
 * Strictly private to the library's own translation units
 * (src/net.c, src/connect_async.c, src/matchmaking.c). Not part of the
 * public API -- do not install under include/. Callers who reach past
 * the public headers are on their own.
 */

#ifndef SATURN_IO_INTERNAL_H
#define SATURN_IO_INTERNAL_H

#include "saturn_io/net.h"
#include "saturn_io/uart.h"
#include "saturn_io/framing.h"
#include "saturn_io/transport.h"
#include "saturn_io/modem.h"
#include "saturn_io/at.h"

#include <stdbool.h>
#include <stdint.h>

/*============================================================================
 * Internal type: library singleton state
 *
 * Defined here so src/connect_async.c and src/matchmaking.c can share
 * the same state without duplicating logic. Not for public consumption.
 *============================================================================*/

#define SATURN_IO_RINGBUF_SIZE  512   /* Must be power of 2 */
#define SATURN_IO_RINGBUF_MASK  (SATURN_IO_RINGBUF_SIZE - 1)

/* Hard upper bound on the optional TX ring buffer capacity. */
#define SATURN_IO_TX_BUFFER_MAX 2048

typedef struct {
    volatile uint8_t  buf[SATURN_IO_RINGBUF_SIZE];
    volatile uint16_t head;
    volatile uint16_t tail;
} saturn_io_ringbuf_t;

typedef struct {
    uint8_t  buf[SATURN_IO_TX_BUFFER_MAX];
    uint32_t cap;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
} saturn_io_txbuf_t;

struct saturn_io_net_s {
    bool                        initialized;
    saturn_io_config_t      config;
    saturn_io_state_t       state;
    saturn_io_stats_t       stats;
    saturn_uart16550_t          uart;
    saturn_io_frame_rx_t    rx;
    bool                        uart_found;
    bool                        uart_open;      /* saturn_io_open(): raw I/O with no call */
    int                         reconnect_attempts;
    saturn_io_ringbuf_t     ringbuf;
    bool                        irq_active;

    uint32_t                    dial_timeout_iters;

    saturn_io_txbuf_t       txbuf;
    bool                        txbuf_enabled;

    uint32_t                    heartbeat_ticks_period;
    uint32_t                    heartbeat_ticks_remaining;
    uint32_t                    heartbeat_rx_watchdog;

    const saturn_io_transport_t* transport;

    char                        last_modem_response[SATURN_IO_MODEM_LINE_MAX];
    int                         last_modem_response_len;
    uint16_t                    probe_baud_divisor;

    /* XBAND profile */
    saturn_io_at_t              at;
    uint32_t                    clk_fields;
    bool                        clk_last_vb;
    volatile uint8_t            irq_msr;
    bool                        irq_bios;

#if defined(__SATURN__)
    uint32_t                    saved_vector;
    void*                       saved_uint;
#endif
};

extern struct saturn_io_net_s s_net;

/*============================================================================
 * UART windows: candidate 0 is the confirmed NetLink window, then
 * config.advanced.extra_uart_addrs in order.
 *============================================================================*/

#define SATURN_IO_NETLINK_UART_BASE   0x25895001u
#define SATURN_IO_NETLINK_UART_STRIDE 4u

/* How long after power-up a silent bus (no candidate answering at all) is
 * polled before detection gives up; a window that answers gets the full wait. */
#ifndef SATURN_IO_ABSENT_MS
#define SATURN_IO_ABSENT_MS 250u
#endif

#define SATURN_IO_DETECT_MS 3000u

int saturn_io_uart_candidate_count(void);
saturn_uart16550_t saturn_io_uart_candidate(int i);

/* saturn_io_detect_begin() over config.advanced.extra_uart_addrs. */
void saturn_io_detect_begin_cfg(saturn_io_detect_t* d, uint32_t power_on_ms);
/* Caches addr as the library's UART. */
void saturn_io_detect_adopt(const saturn_io_uart_addr_t* addr);

/* Helpers shared between translation units. */
void saturn_io_set_state(saturn_io_state_t new_state,
                              saturn_io_status_t status);
void saturn_io_report(const char* msg);

static inline bool saturn_io_xband(void) {
    return s_net.config.profile == SATURN_IO_PROFILE_XBAND;
}

/* XBAND-profile session plumbing shared by the blocking and async paths. */
uint32_t saturn_io_now_ms(void);
bool saturn_io_detect_once(void);
void saturn_io_session_begin(uint16_t divisor);
saturn_io_at_state_t saturn_io_session_pump(void);
saturn_io_status_t saturn_io_session_status(void);
void saturn_io_session_online(void);

#endif /* SATURN_IO_INTERNAL_H */

/**
 * saturn_io/uart.h - 16550 UART Driver for Saturn NetLink Modem
 *
 * The Saturn NetLink modem (MK-80118) exposes a 16550-compatible UART on
 * the A-bus (cartridge slot). The modem contains a Rockwell L39 controller
 * (6502-based) connected to an RC288DPi V.34 data pump. The L39 presents
 * standard Hayes AT commands over the UART interface — no proprietary
 * protocol is needed.
 *
 * IMPORTANT: Two Saturn-specific quirks are required for correct operation:
 *
 * 1. SMPC command 0x0A (NEON) must be sent to power on the modem before
 *    any register access. Without this, the hardware is unpowered.
 *    Call saturn_netlink_smpc_enable() before using any UART functions,
 *    and check its return value: it is false when the SMPC never
 *    acknowledged the command (modem absent, or an emulator that does
 *    not implement NEON/NEOFF). On false the UART window is unpowered
 *    and every function below will read garbage or open bus.
 *
 * 2. After each register read or write, a byte (0xFF, or 0x00 with
 *    retail_quirk) must be written to address 0x2582503D. The purpose is
 *    undocumented but required on real hardware.
 *    This is handled automatically by saturn_uart_reg_read/write().
 *
 * Register base: 0x25895001 (stride 4, odd-byte addresses)
 * Interrupt: SCU External Interrupt 12 (vector 0x5C)
 *
 * Sources:
 *   - Yabause/Kronos netlink.c: register map and AT command handling
 *     https://github.com/Yabause/yabause/blob/master/yabause/src/netlink.c
 *   - CyberWarriorX (Theo Berkau) on SegaXtreme: SMPC enable + quirk addr
 *     https://segaxtreme.net/threads/yabause-netlink-code.24153/
 *   - SegaXtreme NetLink ROM dumps thread: L39 and hardware details
 *     https://segaxtreme.net/threads/netlink-rom-dumps.24942/
 *   - Yabause Wiki SMPC page: command 0x0A = NEON, 0x0B = NEOFF
 *     http://wiki.yabause.org/index.php5?title=SMPC
 */

#ifndef SATURN_IO_UART_H
#define SATURN_IO_UART_H

#include <stdint.h>
#include <stdbool.h>

/* =========================================================================
 * UART Instance — configurable base address and stride
 * ========================================================================= */

typedef struct saturn_uart16550 {
    uint32_t base;    /* Register base address (e.g. 0x25895001) */
    uint32_t stride;  /* Bytes between registers (e.g. 4) */
    uint8_t  retail_quirk;  /* 1: post-access write 0x00 (XBAND profile); 0: 0xFF.
                               Zero-initialise, or the quirk value is garbage. */
} saturn_uart16550_t;

/* =========================================================================
 * SMPC Modem Power Control
 *
 * The NetLink modem must be powered on via SMPC before any UART register
 * access. SMPC command 0x0A (NEON) enables the modem; 0x0B (NEOFF)
 * disables it. These follow the same ON=even/OFF=odd pattern as SNDON
 * (0x06)/SNDOFF (0x07) and CDON (0x08)/CDOFF (0x09).
 *
 * Source: CyberWarriorX, SegaXtreme "Yabause Netlink Code" thread
 *         https://segaxtreme.net/threads/yabause-netlink-code.24153/
 * ========================================================================= */

#if defined(__SATURN__)

#define SATURN_SMPC_COMREG  (*(volatile uint8_t*)0x2010001F)
#define SATURN_SMPC_SF      (*(volatile uint8_t*)0x20100063)
#define SATURN_SMPC_IREG(n) (*(volatile uint8_t*)(0x20100001u + 2u * (n)))
#define SATURN_SCU_AIACK    (*(volatile uint32_t*)0x25FE00A8)
#define SATURN_SCU_ASR0     (*(volatile uint32_t*)0x25FE00B0)
#define SATURN_NETLINK_SETTLE_ADDR (*(volatile uint8_t*)0x2580502D)

#else /* !__SATURN__ */

/*
 * Host builds (tests/host) have no SMPC. Dereferencing the SH-2 physical
 * addresses would fault, so on a host the two SMPC registers resolve to
 * plain storage instead. This substitutes the register ADDRESS only --
 * the handshake code below is byte-for-byte what the Saturn executes.
 * Nothing here emulates a working SMPC: the backing byte is never
 * cleared by anything, so a host build always walks the SF-stuck
 * timeout path, which is precisely the failure mode under test.
 */
static volatile uint8_t saturn_smpc_host_comreg = 0x00;
static volatile uint8_t saturn_smpc_host_sf     = 0x00;

static volatile uint8_t saturn_smpc_host_ireg[7];
static volatile uint32_t saturn_scu_host_aiack, saturn_scu_host_asr0;
static volatile uint8_t saturn_netlink_host_settle;

#define SATURN_SMPC_COMREG  saturn_smpc_host_comreg
#ifdef SATURN_UART_BUS_HOOKS
/* Bus-level host tests supply an SMPC that answers. */
volatile uint8_t* saturn_smpc_test_sf(void);
#define SATURN_SMPC_SF      (*saturn_smpc_test_sf())
#else
#define SATURN_SMPC_SF      saturn_smpc_host_sf
#endif
#define SATURN_SMPC_IREG(n) saturn_smpc_host_ireg[(n)]
#define SATURN_SCU_AIACK    saturn_scu_host_aiack
#define SATURN_SCU_ASR0     saturn_scu_host_asr0
#define SATURN_NETLINK_SETTLE_ADDR saturn_netlink_host_settle

#endif /* __SATURN__ */

#define SATURN_SMPC_CMD_NEON   0x0A  /* NetLink Enable ON  */
#define SATURN_SMPC_CMD_NEOFF  0x0B  /* NetLink Enable OFF */

/**
 * Busy-wait iteration cap for one SMPC SF handshake edge.
 *
 * This is an ITERATION COUNT, not wall-clock time. It is therefore
 * approximate and drifts with cache state, which SH-2 is executing,
 * SCU bus contention and compiler version. Do not treat it as a
 * calibrated timer.
 *
 * Sizing rationale: the library's reference busy-wait cadence
 * (seconds_to_loop_iters() in net.c) is ~3,000,000 iterations/second on
 * a Saturn SH-2. The wait loop below is one volatile byte read plus a
 * test, so it runs at roughly that order of magnitude. 2,000,000
 * iterations is therefore very roughly 0.5-0.7 s of spin per edge.
 *
 * That is comfortably longer than any legitimate SMPC command -- even
 * the slow ones (SYSRES / CDON / SNDON family, INTBACK) complete in
 * single-digit to low-tens of milliseconds, so real hardware clears SF
 * two orders of magnitude inside this budget. It is also short enough
 * that a machine which never clears SF (observed on Beetle Saturn /
 * mednafen, which does not model the NetLink SMPC commands) degrades in
 * under a second per command instead of hanging the console forever.
 *
 * Define it before including this header to override per target.
 */
#ifndef SATURN_SMPC_WAIT_ITERS
#define SATURN_SMPC_WAIT_ITERS  2000000UL
#endif

/**
 * Wait (bounded) for the SMPC status flag to clear.
 *
 * @return true if SF cleared, false if the iteration cap was reached.
 */
static inline bool saturn_smpc_wait_ready(void) {
    for (uint32_t i = 0; i < SATURN_SMPC_WAIT_ITERS; i++) {
        if ((SATURN_SMPC_SF & 0x01) == 0) return true;
    }
    return false;
}

/**
 * Cheap SMPC liveness probe.
 *
 * Reads SF with a bounded wait and reports whether the SMPC ever
 * declares itself idle. Issues no command and mutates no register, so
 * it is safe to call before deciding to arm the modem at all.
 *
 * @return true if SF is (or becomes) clear, false if it is stuck set.
 */
static inline bool saturn_smpc_responding(void) {
    return saturn_smpc_wait_ready();
}

/**
 * Send an SMPC command and wait (bounded) for completion.
 *
 * Both the pre-command ready wait and the post-command completion wait
 * are capped at SATURN_SMPC_WAIT_ITERS iterations. Earlier versions of
 * this function spun forever on both, hard-locking the caller with no
 * diagnostic on any machine that never clears SF.
 *
 * @return true if the SMPC acknowledged and completed the command,
 *         false on timeout (treat as "SMPC/modem not present").
 */
static inline bool saturn_smpc_command(uint8_t cmd) {
    if (!saturn_smpc_wait_ready()) return false;   /* never went idle */
    SATURN_SMPC_SF = 0x01;
    SATURN_SMPC_COMREG = cmd;
    return saturn_smpc_wait_ready();               /* completion */
}

/**
 * Power on the NetLink modem via SMPC.
 * Must be called before any UART register access.
 * Includes a settling delay for the L39 controller to boot from EEPROM.
 *
 * Returns early (skipping the settle delays) if either SMPC command
 * times out, so a modem-less machine costs one command budget rather
 * than several seconds of pointless settling.
 *
 * @return true if the modem was powered on; false if SMPC did not
 *         respond. On false, do NOT proceed to UART register access --
 *         the modem is unpowered or absent.
 */
static inline bool saturn_netlink_smpc_enable(void) {
    /* Disable first for a clean power cycle */
    if (!saturn_smpc_command(SATURN_SMPC_CMD_NEOFF)) return false;
    for (volatile uint32_t i = 0; i < 100000; i++);

    /* Enable modem */
    if (!saturn_smpc_command(SATURN_SMPC_CMD_NEON)) return false;

    /* L39 boots from 128Kx8 EEPROM (MX27C1000) — give it time */
    for (volatile uint32_t i = 0; i < 2000000; i++);

    return true;
}

/**
 * XBAND profile: SMPC command as the retail driver issues it -- wait SF
 * (bounded here), SF=1, IREG0-2 = 00 00 F0, COMREG, no completion wait.
 */
static inline bool saturn_netlink_smpc_issue(uint8_t cmd) {
    if (!saturn_smpc_wait_ready()) return false;
    SATURN_SMPC_SF = 0x01;
    SATURN_SMPC_IREG(0) = 0x00;
    SATURN_SMPC_IREG(1) = 0x00;
    SATURN_SMPC_IREG(2) = 0xF0;
    SATURN_SMPC_COMREG = cmd;
    return true;
}

/* Retail delay between NEOFF and NEON: 104,999 passes of a 4-cycle loop. */
static inline void saturn_netlink_power_delay(void) {
#if defined(__SATURN__)
    uint32_t n = 0x19A27;
    __asm__ volatile("1: dt %0\n\tbf.s 1b\n\tnop" : "+r"(n) : : "t");
#endif
}

/**
 * XBAND profile power-up, retail order: NEOFF, delay, NEON, ASR0 = 0x21.
 * No settle: callers poll for the UART and resync. The trailing bounded
 * SF wait only reports an absent SMPC.
 * @return false if the SMPC did not respond.
 */
static inline bool saturn_netlink_smpc_enable_retail(void) {
    if (!saturn_netlink_smpc_issue(SATURN_SMPC_CMD_NEOFF)) return false;
    saturn_netlink_power_delay();
    if (!saturn_netlink_smpc_issue(SATURN_SMPC_CMD_NEON)) return false;
    SATURN_SCU_ASR0 = 0x00000021u;
    return saturn_smpc_wait_ready();
}

/**
 * Power off the NetLink modem via SMPC.
 *
 * @return true if SMPC acknowledged the command, false on timeout.
 */
static inline bool saturn_netlink_smpc_disable(void) {
    return saturn_smpc_command(SATURN_SMPC_CMD_NEOFF);
}

/* =========================================================================
 * Register Access
 *
 * Saturn-specific quirk: after each UART register access (read or write),
 * a byte must be written to address 0x2582503D. This address appears in the
 * Yabause NetlinkWriteByte handler (case 0x2503D, marked "???") and was
 * documented by CyberWarriorX on SegaXtreme. The exact purpose is unknown
 * but omitting it causes communication failures on real hardware.
 *
 * Source: CyberWarriorX, SegaXtreme "Yabause Netlink Code" thread
 *         https://segaxtreme.net/threads/yabause-netlink-code.24153/
 * ========================================================================= */

/**
 * Post-access quirk address and default value. A UART with retail_quirk
 * set writes 0x00 instead, as the retail XBAND driver does.
 */
#define SATURN_NETLINK_QUIRK_ADDR  (*(volatile uint8_t*)0x2582503D)
#define SATURN_NETLINK_QUIRK_VALUE 0xFF

/**
 * Perform the required post-access write.
 */
#define SATURN_NETLINK_POST_ACCESS() \
    do { SATURN_NETLINK_QUIRK_ADDR = SATURN_NETLINK_QUIRK_VALUE; } while (0)

/**
 * Raw register address (no quirk). Use saturn_uart_reg_read/write instead
 * for normal operation. This macro is provided for detection probing where
 * the quirk address itself might not be mapped.
 */
#define SATURN_UART_REG_RAW(u, n) \
    (*(volatile uint8_t*)((u)->base + (uint32_t)(n) * (u)->stride))

#define SATURN_NETLINK_POST_ACCESS_FOR(u) do { \
    SATURN_NETLINK_QUIRK_ADDR = (u)->retail_quirk ? 0x00 : SATURN_NETLINK_QUIRK_VALUE; \
} while (0)

/* Host tests only: route register access to a fake UART. */
#ifdef SATURN_UART_TEST_HOOKS
uint8_t saturn_uart_test_read(const saturn_uart16550_t* uart, int reg);
void saturn_uart_test_write(const saturn_uart16550_t* uart, int reg, uint8_t val);
#endif

/* Host tests only: route every A-bus byte access (registers and quirk) to a fake bus. */
#ifdef SATURN_UART_BUS_HOOKS
uint8_t saturn_uart_bus_read(uint32_t addr);
void saturn_uart_bus_write(uint32_t addr, uint8_t val);
#endif

/** Register access without the post-access quirk (detection only). */
static inline uint8_t saturn_uart_raw_read(const saturn_uart16550_t* uart, int reg) {
#ifdef SATURN_UART_BUS_HOOKS
    return saturn_uart_bus_read(uart->base + (uint32_t)reg * uart->stride);
#else
    return SATURN_UART_REG_RAW(uart, reg);
#endif
}

static inline void saturn_uart_raw_write(const saturn_uart16550_t* uart, int reg, uint8_t val) {
#ifdef SATURN_UART_BUS_HOOKS
    saturn_uart_bus_write(uart->base + (uint32_t)reg * uart->stride, val);
#else
    SATURN_UART_REG_RAW(uart, reg) = val;
#endif
}

static inline void saturn_uart_post_access(const saturn_uart16550_t* uart) {
#ifdef SATURN_UART_BUS_HOOKS
    saturn_uart_bus_write(0x2582503Du, uart->retail_quirk ? 0x00 : SATURN_NETLINK_QUIRK_VALUE);
#else
    SATURN_NETLINK_POST_ACCESS_FOR(uart);
#endif
}

/**
 * Read a UART register with post-access quirk.
 */
static inline uint8_t saturn_uart_reg_read(const saturn_uart16550_t* uart,
                                            int reg) {
#ifdef SATURN_UART_TEST_HOOKS
    return saturn_uart_test_read(uart, reg);
#else
    uint8_t val = saturn_uart_raw_read(uart, reg);
    saturn_uart_post_access(uart);
    return val;
#endif
}

/**
 * Write a UART register with post-access quirk.
 */
static inline void saturn_uart_reg_write(const saturn_uart16550_t* uart,
                                          int reg, uint8_t val) {
#ifdef SATURN_UART_TEST_HOOKS
    saturn_uart_test_write(uart, reg, val);
#else
    saturn_uart_raw_write(uart, reg, val);
    saturn_uart_post_access(uart);
#endif
}

/* Backward-compatible macro — prefer saturn_uart_reg_read/write */
#define SATURN_UART_REG(u, n)  SATURN_UART_REG_RAW(u, n)

/* Register indices */
#define SATURN_UART_RBR  0   /* Receive Buffer Register (read)           */
#define SATURN_UART_THR  0   /* Transmit Holding Register (write)        */
#define SATURN_UART_DLL  0   /* Divisor Latch Low (when DLAB=1)          */
#define SATURN_UART_IER  1   /* Interrupt Enable (or DLM when DLAB=1)    */
#define SATURN_UART_DLM  1   /* Divisor Latch High (when DLAB=1)         */
#define SATURN_UART_IIR  2   /* Interrupt Identification (read)          */
#define SATURN_UART_FCR  2   /* FIFO Control Register (write)            */
#define SATURN_UART_LCR  3   /* Line Control Register                    */
#define SATURN_UART_MCR  4   /* Modem Control Register                   */
#define SATURN_UART_LSR  5   /* Line Status Register                     */
#define SATURN_UART_MSR  6   /* Modem Status Register                    */
#define SATURN_UART_SCR  7   /* Scratch Register                         */

/* =========================================================================
 * LSR - Line Status Register bits
 * ========================================================================= */

#define SATURN_UART_LSR_DR    0x01  /* Data Ready */
#define SATURN_UART_LSR_OE    0x02  /* Overrun Error */
#define SATURN_UART_LSR_PE    0x04  /* Parity Error */
#define SATURN_UART_LSR_FE    0x08  /* Framing Error */
#define SATURN_UART_LSR_BI    0x10  /* Break Interrupt */
#define SATURN_UART_LSR_THRE  0x20  /* THR Empty */
#define SATURN_UART_LSR_TEMT  0x40  /* Transmitter Empty */
#define SATURN_UART_LSR_ERR   0x80  /* Error in FIFO */

/* =========================================================================
 * LCR - Line Control Register bits
 * ========================================================================= */

#define SATURN_UART_LCR_WLS0  0x01  /* Word Length Select bit 0 */
#define SATURN_UART_LCR_WLS1  0x02  /* Word Length Select bit 1 */
#define SATURN_UART_LCR_STB   0x04  /* Stop Bits (0=1, 1=2) */
#define SATURN_UART_LCR_PEN   0x08  /* Parity Enable */
#define SATURN_UART_LCR_EPS   0x10  /* Even Parity Select */
#define SATURN_UART_LCR_BRK   0x40  /* Break Control */
#define SATURN_UART_LCR_DLAB  0x80  /* Divisor Latch Access Bit */

/* 8N1 = WLS1|WLS0 (8-bit), no parity, 1 stop bit */
#define SATURN_UART_LCR_8N1   (SATURN_UART_LCR_WLS0 | SATURN_UART_LCR_WLS1)

/* =========================================================================
 * MCR - Modem Control Register bits
 * ========================================================================= */

#define SATURN_UART_MCR_DTR   0x01  /* Data Terminal Ready */
#define SATURN_UART_MCR_RTS   0x02  /* Request To Send */
#define SATURN_UART_MCR_OUT1  0x04  /* Output 1 */
#define SATURN_UART_MCR_OUT2  0x08  /* Output 2 (enables interrupts) */
#define SATURN_UART_MCR_LOOP  0x10  /* Loopback mode */

/* =========================================================================
 * MSR - Modem Status Register bits
 * ========================================================================= */

#define SATURN_UART_MSR_DCTS  0x01  /* Delta CTS */
#define SATURN_UART_MSR_DDSR  0x02  /* Delta DSR */
#define SATURN_UART_MSR_TERI  0x04  /* Trailing Edge RI */
#define SATURN_UART_MSR_DDCD  0x08  /* Delta DCD */
#define SATURN_UART_MSR_CTS   0x10  /* Clear To Send */
#define SATURN_UART_MSR_DSR   0x20  /* Data Set Ready */
#define SATURN_UART_MSR_RI    0x40  /* Ring Indicator */
#define SATURN_UART_MSR_DCD   0x80  /* Data Carrier Detect */

/* =========================================================================
 * FCR - FIFO Control Register bits
 * ========================================================================= */

#define SATURN_UART_FCR_ENABLE   0x01  /* Enable FIFOs */
#define SATURN_UART_FCR_RXRESET  0x02  /* Reset RX FIFO */
#define SATURN_UART_FCR_TXRESET  0x04  /* Reset TX FIFO */

/* Enable + clear both FIFOs */
#define SATURN_UART_FCR_INIT \
    (SATURN_UART_FCR_ENABLE | SATURN_UART_FCR_RXRESET | SATURN_UART_FCR_TXRESET)

/* =========================================================================
 * IER / IIR - Interrupt Enable and Identification Register bits
 * ========================================================================= */

#define SATURN_UART_IER_RDA    0x01  /* Received data available */
#define SATURN_UART_IER_THRE   0x02  /* THR empty */
#define SATURN_UART_IER_RLS    0x04  /* Receiver line status */
#define SATURN_UART_IER_MS     0x08  /* Modem status */

#define SATURN_UART_IIR_NOINT  0x01  /* No interrupt pending */

/* =========================================================================
 * Detection
 *
 * Detection never uses the post-access quirk (a write to 0x2582503D), and
 * writes nothing until saturn_uart_look() has read a 16550 signature.
 * ========================================================================= */

typedef enum {
    SATURN_UART_SILENT = 0,   /* open bus (LSR 0xFF) or one value on every register */
    SATURN_UART_FOREIGN,      /* something answered, but not a 16550 */
    SATURN_UART_PLAUSIBLE     /* reads like a 16550; safe to scratch-test */
} saturn_uart_look_t;

/**
 * Read-only 16550 signature: LSR, IIR, LCR, MCR (no RBR or MSR, so a live
 * call loses no byte and no delta). Reserved IIR bits 4-5 and MCR bits 5-7
 * read 0, TEMT implies THRE, and IIR bit 0 is set when IER enables nothing.
 */
static inline saturn_uart_look_t saturn_uart_look(const saturn_uart16550_t* uart) {
    uint8_t lsr = saturn_uart_raw_read(uart, SATURN_UART_LSR);
    uint8_t iir = saturn_uart_raw_read(uart, SATURN_UART_IIR);
    uint8_t lcr = saturn_uart_raw_read(uart, SATURN_UART_LCR);
    uint8_t mcr = saturn_uart_raw_read(uart, SATURN_UART_MCR);

    if (lsr == 0xFF || (lsr == iir && iir == lcr && lcr == mcr))
        return SATURN_UART_SILENT;
    if ((iir & 0x30) || (mcr & 0xE0))
        return SATURN_UART_FOREIGN;
    if ((lsr & SATURN_UART_LSR_TEMT) && !(lsr & SATURN_UART_LSR_THRE))
        return SATURN_UART_FOREIGN;
    if (!(lcr & SATURN_UART_LCR_DLAB) && !(iir & SATURN_UART_IIR_NOINT)
            && (saturn_uart_raw_read(uart, SATURN_UART_IER) & 0x0F) == 0)
        return SATURN_UART_FOREIGN;
    return SATURN_UART_PLAUSIBLE;
}

static inline bool saturn_uart_scratch_test(const saturn_uart16550_t* uart) {
    saturn_uart_raw_write(uart, SATURN_UART_SCR, 0xA5);
    for (volatile int i = 0; i < 100; i++);
    if (saturn_uart_raw_read(uart, SATURN_UART_SCR) != 0xA5) return false;
    saturn_uart_raw_write(uart, SATURN_UART_SCR, 0x5A);
    for (volatile int i = 0; i < 100; i++);
    return saturn_uart_raw_read(uart, SATURN_UART_SCR) == 0x5A;
}

/**
 * Detect a 16550 at the configured base: the read-only signature, then a
 * scratch-register write/readback.
 *
 * @return true if a 16550 appears to be present
 */
static inline bool saturn_uart_detect(const saturn_uart16550_t* uart) {
    return saturn_uart_look(uart) == SATURN_UART_PLAUSIBLE
        && saturn_uart_scratch_test(uart);
}

/**
 * Extended detection that logs individual register values.
 * scr_a5/scr_5a are 0 when the signature failed and nothing was written.
 */
typedef struct {
    uint8_t lsr;
    uint8_t msr;
    uint8_t iir;
    uint8_t scr_a5;    /* readback after writing 0xA5 */
    uint8_t scr_5a;    /* readback after writing 0x5A */
    bool    detected;
    saturn_uart_look_t look;
} saturn_uart_detect_result_t;

static inline saturn_uart_detect_result_t
saturn_uart_detect_verbose(const saturn_uart16550_t* uart) {
    saturn_uart_detect_result_t r = {0};

    r.look = saturn_uart_look(uart);
    r.lsr = saturn_uart_raw_read(uart, SATURN_UART_LSR);
    r.iir = saturn_uart_raw_read(uart, SATURN_UART_IIR);
    if (r.look != SATURN_UART_PLAUSIBLE) return r;

    r.msr = saturn_uart_raw_read(uart, SATURN_UART_MSR);
    saturn_uart_raw_write(uart, SATURN_UART_SCR, 0xA5);
    for (volatile int i = 0; i < 100; i++);
    r.scr_a5 = saturn_uart_raw_read(uart, SATURN_UART_SCR);
    saturn_uart_raw_write(uart, SATURN_UART_SCR, 0x5A);
    for (volatile int i = 0; i < 100; i++);
    r.scr_5a = saturn_uart_raw_read(uart, SATURN_UART_SCR);

    r.detected = (r.scr_a5 == 0xA5) && (r.scr_5a == 0x5A);
    return r;
}

/* =========================================================================
 * Initialization
 * ========================================================================= */

/**
 * Set baud rate via the 16550 divisor latch.
 * @param divisor  16-bit divisor value (DLL:DLM)
 */
static inline void saturn_uart_set_baud(const saturn_uart16550_t* uart,
                                         uint16_t divisor) {
    uint8_t lcr = saturn_uart_reg_read(uart, SATURN_UART_LCR);

    /* Set DLAB to access divisor latch */
    saturn_uart_reg_write(uart, SATURN_UART_LCR, lcr | SATURN_UART_LCR_DLAB);

    /* Write divisor */
    saturn_uart_reg_write(uart, SATURN_UART_DLL, (uint8_t)(divisor & 0xFF));
    saturn_uart_reg_write(uart, SATURN_UART_DLM, (uint8_t)((divisor >> 8) & 0xFF));

    /* Clear DLAB */
    saturn_uart_reg_write(uart, SATURN_UART_LCR, lcr & ~SATURN_UART_LCR_DLAB);
}

/**
 * Initialize the 16550 UART for 8N1 communication.
 * @param divisor  Baud rate divisor (0 = don't change baud)
 */
static inline void saturn_uart_init(const saturn_uart16550_t* uart,
                                     uint16_t divisor) {
    /* Disable interrupts */
    saturn_uart_reg_write(uart, SATURN_UART_IER, 0x00);

    /* Set 8N1 line format */
    saturn_uart_reg_write(uart, SATURN_UART_LCR, SATURN_UART_LCR_8N1);

    /* Set baud rate if requested */
    if (divisor > 0) {
        saturn_uart_set_baud(uart, divisor);
    }

    /* Enable and clear FIFOs */
    saturn_uart_reg_write(uart, SATURN_UART_FCR, SATURN_UART_FCR_INIT);

    /* Assert DTR, RTS, and OUT2 — L39 controller may need OUT2 as host-ready */
    saturn_uart_reg_write(uart, SATURN_UART_MCR,
        SATURN_UART_MCR_DTR | SATURN_UART_MCR_RTS | SATURN_UART_MCR_OUT2);

    /* Stabilization delay — modem needs time after DTR/RTS assertion */
    for (volatile int i = 0; i < 50000; i++);
}

#define SATURN_UART_DIVISOR_RETAIL 8   /* 14400 bps at 1.8432 MHz */

/** XBAND profile: dummy read the retail driver issues after each access in init and ISR. */
static inline void saturn_uart_settle(void) {
#ifdef SATURN_UART_BUS_HOOKS
    (void)saturn_uart_bus_read(0x2580502Du);
#else
    (void)SATURN_NETLINK_SETTLE_ADDR;
#endif
}

/**
 * XBAND profile UART init, retail order: clear pending status, drain 16 RX
 * bytes, reset then enable the FIFOs (trigger 14), divisor, 8N1, IER=0
 * (the IRQ path raises it), MCR=DTR|RTS|OUT2.
 * @param divisor  0 = SATURN_UART_DIVISOR_RETAIL.
 */
static inline void saturn_uart_init_retail(const saturn_uart16550_t* uart,
                                            uint16_t divisor) {
    if (divisor == 0) divisor = SATURN_UART_DIVISOR_RETAIL;

    (void)saturn_uart_reg_read(uart, SATURN_UART_MSR); saturn_uart_settle();
    (void)saturn_uart_reg_read(uart, SATURN_UART_LSR); saturn_uart_settle();
    (void)saturn_uart_reg_read(uart, SATURN_UART_IIR); saturn_uart_settle();
    SATURN_SCU_AIACK = 1;
    for (int i = 0; i < 16; i++) (void)saturn_uart_reg_read(uart, SATURN_UART_RBR);

    saturn_uart_reg_write(uart, SATURN_UART_FCR,
        SATURN_UART_FCR_RXRESET | SATURN_UART_FCR_TXRESET);         saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_FCR, 0xC9);             saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_LCR, SATURN_UART_LCR_DLAB); saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_DLL, (uint8_t)divisor);     saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_DLM, (uint8_t)(divisor >> 8)); saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_LCR, SATURN_UART_LCR_8N1);  saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_IER, 0x00);             saturn_uart_settle();
    saturn_uart_reg_write(uart, SATURN_UART_MCR,
        SATURN_UART_MCR_DTR | SATURN_UART_MCR_RTS | SATURN_UART_MCR_OUT2);
    saturn_uart_settle();
}

/** True if MSR reports carrier (DCD). */
static inline bool saturn_uart_dcd(const saturn_uart16550_t* uart) {
    return (saturn_uart_reg_read(uart, SATURN_UART_MSR) & SATURN_UART_MSR_DCD) != 0;
}

/* =========================================================================
 * Status
 * ========================================================================= */

/**
 * Check if TX holding register is empty (ready to send).
 */
static inline bool saturn_uart_tx_ready(const saturn_uart16550_t* uart) {
    return (saturn_uart_reg_read(uart, SATURN_UART_LSR) &
            SATURN_UART_LSR_THRE) != 0;
}

/**
 * Check if received data is available.
 */
static inline bool saturn_uart_rx_ready(const saturn_uart16550_t* uart) {
    return (saturn_uart_reg_read(uart, SATURN_UART_LSR) &
            SATURN_UART_LSR_DR) != 0;
}

/**
 * Check for receive errors (overrun, parity, framing, break).
 */
static inline bool saturn_uart_rx_error(const saturn_uart16550_t* uart) {
    return (saturn_uart_reg_read(uart, SATURN_UART_LSR) &
            (SATURN_UART_LSR_OE | SATURN_UART_LSR_PE |
             SATURN_UART_LSR_FE | SATURN_UART_LSR_BI)) != 0;
}

/**
 * Clear error conditions by reading LSR and RBR.
 */
static inline void saturn_uart_clear_errors(const saturn_uart16550_t* uart) {
    (void)saturn_uart_reg_read(uart, SATURN_UART_LSR);
    (void)saturn_uart_reg_read(uart, SATURN_UART_RBR);
}

/**
 * Read raw LSR value (for diagnostics).
 */
static inline uint8_t saturn_uart_read_lsr(const saturn_uart16550_t* uart) {
    return saturn_uart_reg_read(uart, SATURN_UART_LSR);
}

/**
 * Read raw MSR value (for diagnostics).
 */
static inline uint8_t saturn_uart_read_msr(const saturn_uart16550_t* uart) {
    return saturn_uart_reg_read(uart, SATURN_UART_MSR);
}

/**
 * Read raw IIR value (for diagnostics).
 */
static inline uint8_t saturn_uart_read_iir(const saturn_uart16550_t* uart) {
    return saturn_uart_reg_read(uart, SATURN_UART_IIR);
}

/* =========================================================================
 * Byte I/O
 * ========================================================================= */

/**
 * Send a single byte (blocking with timeout).
 * @return true if sent, false on timeout
 */
static inline bool saturn_uart_putc(const saturn_uart16550_t* uart,
                                     uint8_t c) {
    uint32_t timeout = 200000;
    while (!saturn_uart_tx_ready(uart)) {
        if (--timeout == 0) return false;
    }
    saturn_uart_reg_write(uart, SATURN_UART_THR, c);
    return true;
}

/**
 * Receive a single byte (blocking).
 */
static inline uint8_t saturn_uart_getc(const saturn_uart16550_t* uart) {
    while (!saturn_uart_rx_ready(uart));
    return saturn_uart_reg_read(uart, SATURN_UART_RBR);
}

/**
 * Receive a byte with timeout.
 * @return received byte (0-255), or -1 on timeout
 */
static inline int saturn_uart_getc_timeout(const saturn_uart16550_t* uart,
                                            uint32_t timeout) {
    while (timeout--) {
        if (saturn_uart_rx_ready(uart)) {
            return saturn_uart_reg_read(uart, SATURN_UART_RBR);
        }
    }
    return -1;
}

/**
 * Send a null-terminated string.
 * @return true if all sent, false on timeout
 */
static inline bool saturn_uart_puts(const saturn_uart16550_t* uart,
                                     const char* str) {
    while (*str) {
        if (!saturn_uart_putc(uart, *str++)) return false;
    }
    return true;
}

/**
 * Read raw bytes into buffer. Resets inter-byte timeout on each byte.
 * @return number of bytes read (0 if nothing received before timeout)
 */
static inline int saturn_uart_read_raw(const saturn_uart16550_t* uart,
                                        char* buf, int max_len,
                                        uint32_t timeout) {
    int idx = 0;
    uint32_t remaining = timeout;

    while (idx < max_len && remaining > 0) {
        if (saturn_uart_rx_ready(uart)) {
            if (saturn_uart_rx_error(uart)) {
                saturn_uart_clear_errors(uart);
            }
            buf[idx++] = (char)saturn_uart_reg_read(uart, SATURN_UART_RBR);
            remaining = timeout;  /* reset inter-byte timeout */
        } else {
            remaining--;
        }
    }
    return idx;
}

/**
 * Flush any pending received data. Bounded: open bus reads LSR as 0xFF
 * (DR stuck set), which would otherwise spin forever with no modem.
 */
static inline void saturn_uart_flush_rx(const saturn_uart16550_t* uart) {
    for (int n = 0; n < 1024 && saturn_uart_rx_ready(uart); n++) {
        (void)saturn_uart_reg_read(uart, SATURN_UART_RBR);
    }
}

/* =========================================================================
 * Loopback Self-Test
 * ========================================================================= */

/**
 * Test UART data path using 16550 built-in loopback mode (MCR bit 4).
 * Sends a test byte through the internal loopback and verifies readback.
 * This confirms the TX/RX data path works independent of the modem.
 *
 * @return true if loopback byte matches, false otherwise
 */
static inline bool saturn_uart_loopback_test(const saturn_uart16550_t* uart) {
    uint8_t old_mcr = saturn_uart_reg_read(uart, SATURN_UART_MCR);

    /* Enable loopback mode with DTR + RTS */
    saturn_uart_reg_write(uart, SATURN_UART_MCR,
        SATURN_UART_MCR_LOOP | SATURN_UART_MCR_DTR | SATURN_UART_MCR_RTS);

    /* Flush any pending RX data */
    saturn_uart_flush_rx(uart);

    /* Send test byte */
    saturn_uart_reg_write(uart, SATURN_UART_THR, 0x55);

    /* Wait for loopback to complete */
    for (volatile int i = 0; i < 10000; i++);

    /* Check readback */
    bool ok = saturn_uart_rx_ready(uart) &&
              (saturn_uart_reg_read(uart, SATURN_UART_RBR) == 0x55);

    /* Restore original MCR */
    saturn_uart_reg_write(uart, SATURN_UART_MCR, old_mcr);

    return ok;
}

#endif /* SATURN_IO_UART_H */

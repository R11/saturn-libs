/**
 * saturn_io/at.h - Hayes AT session engine (dial / wait / hang-up)
 *
 * Pure state machine: no register access, no clock of its own. The caller
 * feeds received bytes and a millisecond clock, and supplies a send hook
 * plus an optional DCD probe. src/net.c drives it against the NetLink
 * UART; tests/host drive it against scripted modem replies.
 *
 * Policy follows the retail XBAND / NetLink driver (see the commit that
 * introduced this file for the disassembly references).
 */

#ifndef SATURN_IO_AT_H
#define SATURN_IO_AT_H

#include <stdbool.h>
#include <stdint.h>

/* Retail XBAND-OS init strings and dial prefix (DRAMDB.BIN, padding spaces dropped). */
#define SATURN_IO_AT_DIAL_INIT    "AT &D0&Q6&S1E0V1&C1W2s7=30\\N3X1"
#define SATURN_IO_AT_DIAL_PREFIX  "ATS91=15S92=15DT"
#define SATURN_IO_AT_WAIT_INIT    "AT &D0&Q6&S1E0&C1W2s7=90\\N3X3"

/* Retail windows, in VBlanks at 60 Hz: 90, 180, 2400. */
#define SATURN_IO_AT_RESYNC_MS        1500u
#define SATURN_IO_AT_CMD_MS           3000u
#define SATURN_IO_AT_DIAL_MS          40000u
#define SATURN_IO_AT_RESYNC_BUDGET_MS 9000u
#define SATURN_IO_AT_WAIT_MS          150000u
#define SATURN_IO_AT_DCD_DROP_MS      2000u
#define SATURN_IO_AT_ATH_TRIES        2

#define SATURN_IO_AT_LINE_MAX     96
#define SATURN_IO_AT_CMD_MAX      96

typedef enum {
    SATURN_IO_MODEM_OK = 0,
    SATURN_IO_MODEM_ERROR,
    SATURN_IO_MODEM_TIMEOUT_ERR,
    SATURN_IO_MODEM_CONNECT,
    SATURN_IO_MODEM_NO_CARRIER,
    SATURN_IO_MODEM_BUSY,
    SATURN_IO_MODEM_NO_DIALTONE,
    SATURN_IO_MODEM_NO_ANSWER,
    SATURN_IO_MODEM_RING,
    SATURN_IO_MODEM_UNKNOWN
} saturn_io_modem_result_t;

typedef enum {
    SATURN_IO_AT_ROLE_DIAL = 0,   /* place the call */
    SATURN_IO_AT_ROLE_WAIT        /* be called: answer RING with ATA */
} saturn_io_at_role_t;

typedef enum {
    SATURN_IO_AT_IDLE = 0,
    SATURN_IO_AT_RESYNC_AT,      /* sent "at\r", waiting for OK */
    SATURN_IO_AT_RESYNC_ESC,     /* sent "+++", waiting for OK/BUSY/NO CARRIER */
    SATURN_IO_AT_INIT,           /* sent the role's init line */
    SATURN_IO_AT_CALLING,        /* sent the dial line, waiting for a result */
    SATURN_IO_AT_WAIT_RING,      /* wait role: waiting for RING */
    SATURN_IO_AT_ANSWERING,      /* wait role: sent ATA, waiting for remote CONNECT */
    SATURN_IO_AT_ONLINE,         /* data mode; the engine no longer reads bytes */
    SATURN_IO_AT_HANGUP_ATH,     /* sent "ath0\r" (hang-up, and before every init) */
    SATURN_IO_AT_HANGUP_DCD,     /* waiting for DCD to fall */
    SATURN_IO_AT_HUNG_UP,
    SATURN_IO_AT_FAILED
} saturn_io_at_state_t;

typedef enum {
    SATURN_IO_AT_ERR_NONE = 0,
    SATURN_IO_AT_ERR_NO_RESPONSE,   /* resync never got OK */
    SATURN_IO_AT_ERR_INIT,          /* init line answered ERROR or nothing */
    SATURN_IO_AT_ERR_NO_CARRIER,
    SATURN_IO_AT_ERR_BUSY,
    SATURN_IO_AT_ERR_NO_DIALTONE,
    SATURN_IO_AT_ERR_NO_ANSWER,
    SATURN_IO_AT_ERR_ERROR,         /* dial or ATA answered ERROR */
    SATURN_IO_AT_ERR_TIMEOUT
} saturn_io_at_error_t;

/* carrier() returns 1 for DCD high, 0 for low, -1 if unknown. */
typedef struct {
    void (*send)(void* user, const char* text);
    int  (*carrier)(void* user);
    void* user;
} saturn_io_at_io_t;

typedef struct {
    saturn_io_at_role_t role;
    const char* number;      /* dial: required. wait: "#0xx#" for a DreamPi-style
                                wait, or NULL to wait for RING on a phone line */
    const char* init;        /* NULL = retail init for the role */
    const char* dial_prefix; /* dial role only; NULL = SATURN_IO_AT_DIAL_PREFIX */
    uint32_t    timeout_ms;  /* call phase; 0 = role default */
} saturn_io_at_params_t;

typedef struct saturn_io_at {
    saturn_io_at_state_t state;
    saturn_io_at_error_t error;
    saturn_io_at_params_t p;
    saturn_io_at_io_t io;

    bool     goal_hangup;
    bool     local_connect;   /* wait role: CONNECT seen before RING */
    bool     ring_seen;
    bool     dcd_seen_high;
    bool     dcd_dropped;     /* hang-up: DCD fell after ATH */
    bool     lf_pending;      /* swallow the LF after the final CONNECT */
    uint8_t  ath_tries;
    uint8_t  init_tries;
    uint32_t deadline;
    uint32_t phase_end;       /* resync budget or call-phase limit */

    char     line[SATURN_IO_AT_LINE_MAX];
    int      line_len;
    char     last_result[SATURN_IO_AT_LINE_MAX];
    saturn_io_modem_result_t last_code;
} saturn_io_at_t;

/** Classify one response line. Echoed commands ("AT...", "+++at...") are UNKNOWN. */
saturn_io_modem_result_t saturn_io_at_classify(const char* line);

/** Start a call: resync, ath0, role init, dial or wait. */
void saturn_io_at_start(saturn_io_at_t* at, const saturn_io_at_params_t* p,
                        const saturn_io_at_io_t* io, uint32_t now_ms);

/** Start a hang-up from any state: resync (Hayes escape), ath0, DCD drop. */
void saturn_io_at_hangup(saturn_io_at_t* at, uint32_t now_ms);

/**
 * Offer one received byte. Returns true if the modem layer consumed it,
 * false if it belongs to the application (state is ONLINE).
 */
bool saturn_io_at_feed(saturn_io_at_t* at, uint8_t byte, uint32_t now_ms);

/** Advance timeouts and carrier checks. Returns the current state. */
saturn_io_at_state_t saturn_io_at_step(saturn_io_at_t* at, uint32_t now_ms);

static inline bool saturn_io_at_busy(const saturn_io_at_t* at) {
    return at->state != SATURN_IO_AT_IDLE && at->state != SATURN_IO_AT_ONLINE &&
           at->state != SATURN_IO_AT_HUNG_UP && at->state != SATURN_IO_AT_FAILED;
}

const char* saturn_io_at_state_name(saturn_io_at_state_t s);
const char* saturn_io_at_error_name(saturn_io_at_error_t e);

#endif /* SATURN_IO_AT_H */

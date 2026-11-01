/**
 * at.c - Hayes AT session engine (see saturn_io/at.h)
 */

#include "saturn_io/at.h"

#include <string.h>

static bool at_after(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

static char at_upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static bool at_starts_with(const char* s, const char* prefix)
{
    while (*prefix) {
        if (at_upper(*s++) != *prefix++) return false;
    }
    return true;
}

saturn_io_modem_result_t saturn_io_at_classify(const char* line)
{
    const char* s = line;
    while (*s == ' ' || *s == '\t') s++;

    /* Echo of our own commands, including "+++at" from a resync. */
    while (*s == '+') s++;
    if (at_starts_with(s, "AT")) return SATURN_IO_MODEM_UNKNOWN;
    s = line;
    while (*s == ' ' || *s == '\t') s++;

    if (at_starts_with(s, "OK"))          return SATURN_IO_MODEM_OK;
    if (at_starts_with(s, "CONNECT"))     return SATURN_IO_MODEM_CONNECT;
    if (at_starts_with(s, "RING"))        return SATURN_IO_MODEM_RING;
    if (at_starts_with(s, "NO CARRIER"))  return SATURN_IO_MODEM_NO_CARRIER;
    if (at_starts_with(s, "ERROR"))       return SATURN_IO_MODEM_ERROR;
    if (at_starts_with(s, "BUSY"))        return SATURN_IO_MODEM_BUSY;
    if (at_starts_with(s, "NO DIALTONE") || at_starts_with(s, "NO DIAL TONE"))
        return SATURN_IO_MODEM_NO_DIALTONE;
    if (at_starts_with(s, "NO ANSWER"))   return SATURN_IO_MODEM_NO_ANSWER;

    /* Numeric (V0) result codes; 5 and 9+ are CONNECT <rate> variants. */
    if (s[0] >= '0' && s[0] <= '9') {
        int v = 0, n = 0;
        while (s[n] >= '0' && s[n] <= '9' && n < 3) v = v * 10 + (s[n++] - '0');
        if (s[n] != '\0' && s[n] != ' ') return SATURN_IO_MODEM_UNKNOWN;
        switch (v) {
        case 0: return SATURN_IO_MODEM_OK;
        case 1: return SATURN_IO_MODEM_CONNECT;
        case 2: return SATURN_IO_MODEM_RING;
        case 3: return SATURN_IO_MODEM_NO_CARRIER;
        case 4: return SATURN_IO_MODEM_ERROR;
        case 6: return SATURN_IO_MODEM_NO_DIALTONE;
        case 7: return SATURN_IO_MODEM_BUSY;
        case 8: return SATURN_IO_MODEM_NO_ANSWER;
        default: return (v == 5 || v >= 9) ? SATURN_IO_MODEM_CONNECT
                                           : SATURN_IO_MODEM_UNKNOWN;
        }
    }
    return SATURN_IO_MODEM_UNKNOWN;
}

static void at_tx(saturn_io_at_t* at, const char* text)
{
    if (at->io.send) at->io.send(at->io.user, text);
}

static int at_dcd(saturn_io_at_t* at)
{
    return at->io.carrier ? at->io.carrier(at->io.user) : -1;
}

static void at_fail(saturn_io_at_t* at, saturn_io_at_error_t e)
{
    at->state = SATURN_IO_AT_FAILED;
    at->error = e;
}

static saturn_io_at_error_t at_error_for(saturn_io_modem_result_t r)
{
    switch (r) {
    case SATURN_IO_MODEM_NO_CARRIER:  return SATURN_IO_AT_ERR_NO_CARRIER;
    case SATURN_IO_MODEM_BUSY:        return SATURN_IO_AT_ERR_BUSY;
    case SATURN_IO_MODEM_NO_DIALTONE: return SATURN_IO_AT_ERR_NO_DIALTONE;
    case SATURN_IO_MODEM_NO_ANSWER:   return SATURN_IO_AT_ERR_NO_ANSWER;
    case SATURN_IO_MODEM_ERROR:       return SATURN_IO_AT_ERR_ERROR;
    default:                          return SATURN_IO_AT_ERR_NONE;
    }
}

static void at_build(char* out, const char* a, const char* b, const char* c)
{
    int n = 0;
    const char* parts[3] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        for (const char* s = parts[i]; s && *s && n < SATURN_IO_AT_CMD_MAX - 2; s++)
            out[n++] = *s;
    }
    out[n++] = '\r';
    out[n] = '\0';
}

static void at_resync_begin(saturn_io_at_t* at, uint32_t now)
{
    at->line_len = 0;
    at_tx(at, "at\r");
    at->state = SATURN_IO_AT_RESYNC_AT;
    at->deadline = now + SATURN_IO_AT_RESYNC_MS;
}

static void at_send_ath(saturn_io_at_t* at, uint32_t now)
{
    at->ath_tries++;
    at_tx(at, "ath0\r");
    at->state = SATURN_IO_AT_HANGUP_ATH;
    at->deadline = now + SATURN_IO_AT_CMD_MS;
}

/* After resync both goals hang up first: a call left up by a previous
 * program would otherwise swallow the init line in online-command mode. */
static void at_synced(saturn_io_at_t* at, uint32_t now)
{
    at->ath_tries = 0;
    at_send_ath(at, now);
}

static void at_send_init(saturn_io_at_t* at, uint32_t now)
{
    char cmd[SATURN_IO_AT_CMD_MAX];

    const char* init = at->p.init;
    if (!init) init = (at->p.role == SATURN_IO_AT_ROLE_DIAL) ? SATURN_IO_AT_DIAL_INIT
                                                             : SATURN_IO_AT_WAIT_INIT;
    uint32_t limit = at->p.timeout_ms;

    if (at->p.role == SATURN_IO_AT_ROLE_WAIT && at->p.number) {
        /* Retail Wait sends init and dial as one line. */
        at_build(cmd, init, "DT", at->p.number);
        at_tx(at, cmd);
        at->state = SATURN_IO_AT_CALLING;
        at->deadline = now + (limit ? limit : SATURN_IO_AT_WAIT_MS);
        at->phase_end = at->deadline;
        return;
    }
    at_build(cmd, init, 0, 0);
    at_tx(at, cmd);
    at->state = SATURN_IO_AT_INIT;
    at->deadline = now + SATURN_IO_AT_CMD_MS;
}

static void at_after_init(saturn_io_at_t* at, uint32_t now)
{
    char cmd[SATURN_IO_AT_CMD_MAX];
    uint32_t limit = at->p.timeout_ms;

    if (at->p.role == SATURN_IO_AT_ROLE_DIAL) {
        at_build(cmd, at->p.dial_prefix ? at->p.dial_prefix : SATURN_IO_AT_DIAL_PREFIX,
              at->p.number, 0);
        at_tx(at, cmd);
        at->state = SATURN_IO_AT_CALLING;
        at->deadline = now + (limit ? limit : SATURN_IO_AT_DIAL_MS);
    } else {
        at->state = SATURN_IO_AT_WAIT_RING;
        at->deadline = now + (limit ? limit : SATURN_IO_AT_WAIT_MS);
    }
    at->phase_end = at->deadline;
}

static void at_answer(saturn_io_at_t* at)
{
    at->ring_seen = true;
    at_tx(at, "ata\r");
    at->state = SATURN_IO_AT_ANSWERING;
}

static void at_online(saturn_io_at_t* at)
{
    at->state = SATURN_IO_AT_ONLINE;
    at->lf_pending = true;
}

static void at_hung_up(saturn_io_at_t* at, uint32_t now)
{
    if (at_dcd(at) < 0) {
        at->state = SATURN_IO_AT_HUNG_UP;
        return;
    }
    at->state = SATURN_IO_AT_HANGUP_DCD;
    at->deadline = now + SATURN_IO_AT_DCD_DROP_MS;
}

static void at_on_result(saturn_io_at_t* at, saturn_io_modem_result_t r, uint32_t now)
{
    switch (at->state) {
    case SATURN_IO_AT_RESYNC_AT:
        if (r == SATURN_IO_MODEM_OK) at_synced(at, now);
        break;

    case SATURN_IO_AT_RESYNC_ESC:
        if (r == SATURN_IO_MODEM_OK || r == SATURN_IO_MODEM_BUSY ||
            r == SATURN_IO_MODEM_NO_CARRIER)
            at_synced(at, now);
        else if (r == SATURN_IO_MODEM_ERROR)
            at->deadline = now;              /* retry on the next step */
        break;

    case SATURN_IO_AT_INIT:
        if (r == SATURN_IO_MODEM_OK) at_after_init(at, now);
        else if (r == SATURN_IO_MODEM_ERROR) at_fail(at, SATURN_IO_AT_ERR_INIT);
        break;

    case SATURN_IO_AT_CALLING:
        if (r == SATURN_IO_MODEM_CONNECT) {
            if (at->p.role == SATURN_IO_AT_ROLE_DIAL) {
                at_online(at);
            } else {
                at->local_connect = true;   /* carrier to the network, not the caller */
                at->state = SATURN_IO_AT_WAIT_RING;
            }
        } else if (r == SATURN_IO_MODEM_RING && at->p.role == SATURN_IO_AT_ROLE_WAIT) {
            at_answer(at);
        } else if (at_error_for(r) != SATURN_IO_AT_ERR_NONE) {
            at_fail(at, at_error_for(r));
        }
        break;

    case SATURN_IO_AT_WAIT_RING:
        if (r == SATURN_IO_MODEM_RING) at_answer(at);
        else if (at_error_for(r) != SATURN_IO_AT_ERR_NONE) at_fail(at, at_error_for(r));
        break;

    case SATURN_IO_AT_ANSWERING:
        if (r == SATURN_IO_MODEM_CONNECT) at_online(at);
        else if (at_error_for(r) != SATURN_IO_AT_ERR_NONE) at_fail(at, at_error_for(r));
        break;

    case SATURN_IO_AT_HANGUP_ATH:
        if (!at->goal_hangup) {
            if (r == SATURN_IO_MODEM_OK || r == SATURN_IO_MODEM_NO_CARRIER ||
                r == SATURN_IO_MODEM_ERROR)
                at_send_init(at, now);
        } else if (r == SATURN_IO_MODEM_OK || r == SATURN_IO_MODEM_NO_CARRIER) {
            at_hung_up(at, now);
        } else if (r == SATURN_IO_MODEM_ERROR) {
            at->deadline = now;
        }
        break;

    default:
        break;
    }
}

void saturn_io_at_start(saturn_io_at_t* at, const saturn_io_at_params_t* p,
                        const saturn_io_at_io_t* io, uint32_t now)
{
    memset(at, 0, sizeof(*at));
    at->p = *p;
    at->io = *io;
    at->last_code = SATURN_IO_MODEM_UNKNOWN;
    if (p->role == SATURN_IO_AT_ROLE_DIAL && (!p->number || !p->number[0])) {
        at_fail(at, SATURN_IO_AT_ERR_INIT);
        return;
    }
    at->phase_end = now + SATURN_IO_AT_RESYNC_BUDGET_MS;
    at_resync_begin(at, now);
}

void saturn_io_at_hangup(saturn_io_at_t* at, uint32_t now)
{
    at->goal_hangup = true;
    at->error = SATURN_IO_AT_ERR_NONE;
    at->dcd_dropped = false;
    at->lf_pending = false;
    at->phase_end = now + SATURN_IO_AT_RESYNC_BUDGET_MS;
    at_resync_begin(at, now);
}

bool saturn_io_at_feed(saturn_io_at_t* at, uint8_t b, uint32_t now)
{
    if (at->state == SATURN_IO_AT_ONLINE) {
        if (at->lf_pending && b == '\n') {
            at->lf_pending = false;
            return true;
        }
        at->lf_pending = false;
        return false;
    }
    if (!saturn_io_at_busy(at)) return true;   /* nobody wants it */

    if (b == '\r' || b == '\n') {
        if (at->line_len == 0) return true;
        at->line[at->line_len] = '\0';
        at->line_len = 0;
        saturn_io_modem_result_t r = saturn_io_at_classify(at->line);
        if (r != SATURN_IO_MODEM_UNKNOWN) {
            at->last_code = r;
            memcpy(at->last_result, at->line, sizeof(at->last_result));
            at_on_result(at, r, now);
        }
        return true;
    }
    if (b == 0) return true;
    if (at->line_len < SATURN_IO_AT_LINE_MAX - 1) at->line[at->line_len++] = (char)b;
    return true;
}

saturn_io_at_state_t saturn_io_at_step(saturn_io_at_t* at, uint32_t now)
{
    int dcd = at_dcd(at);

    switch (at->state) {
    case SATURN_IO_AT_RESYNC_AT:
        if (at_after(now, at->deadline)) {
            /* The at-wait doubled as the escape's leading guard time. */
            at_tx(at, "+++");
            at->state = SATURN_IO_AT_RESYNC_ESC;
            at->deadline = now + SATURN_IO_AT_RESYNC_MS;
        }
        break;

    case SATURN_IO_AT_RESYNC_ESC:
        if (at_after(now, at->deadline)) {
            if (at_after(now, at->phase_end)) at_fail(at, SATURN_IO_AT_ERR_NO_RESPONSE);
            else at_resync_begin(at, now);
        }
        break;

    case SATURN_IO_AT_INIT:
        if (at_after(now, at->deadline)) {
            if (at->init_tries++ == 0) {
                at->phase_end = now + SATURN_IO_AT_RESYNC_BUDGET_MS;
                at_resync_begin(at, now);
            } else {
                at_fail(at, SATURN_IO_AT_ERR_INIT);
            }
        }
        break;

    case SATURN_IO_AT_CALLING:
    case SATURN_IO_AT_WAIT_RING:
    case SATURN_IO_AT_ANSWERING:
        if (dcd > 0) at->dcd_seen_high = true;
        if (at->local_connect && at->dcd_seen_high && dcd == 0) {
            at_fail(at, SATURN_IO_AT_ERR_NO_CARRIER);
            break;
        }
        if (at_after(now, at->phase_end)) at_fail(at, SATURN_IO_AT_ERR_TIMEOUT);
        break;

    case SATURN_IO_AT_HANGUP_ATH:
        if (at_after(now, at->deadline)) {
            if (at->ath_tries < SATURN_IO_AT_ATH_TRIES) at_send_ath(at, now);
            else if (!at->goal_hangup) at_send_init(at, now);
            else at_fail(at, SATURN_IO_AT_ERR_NO_RESPONSE);
        }
        break;

    case SATURN_IO_AT_HANGUP_DCD:
        if (dcd == 0) {
            at->dcd_dropped = true;
            at->state = SATURN_IO_AT_HUNG_UP;
        } else if (at_after(now, at->deadline)) {
            at->state = SATURN_IO_AT_HUNG_UP;
        }
        break;

    default:
        break;
    }
    return at->state;
}

const char* saturn_io_at_state_name(saturn_io_at_state_t s)
{
    switch (s) {
    case SATURN_IO_AT_IDLE:        return "IDLE";
    case SATURN_IO_AT_RESYNC_AT:   return "RESYNC AT";
    case SATURN_IO_AT_RESYNC_ESC:  return "RESYNC +++";
    case SATURN_IO_AT_INIT:        return "INIT";
    case SATURN_IO_AT_CALLING:     return "CALLING";
    case SATURN_IO_AT_WAIT_RING:   return "WAIT RING";
    case SATURN_IO_AT_ANSWERING:   return "ANSWERING";
    case SATURN_IO_AT_ONLINE:      return "ONLINE";
    case SATURN_IO_AT_HANGUP_ATH:  return "ATH";
    case SATURN_IO_AT_HANGUP_DCD:  return "DCD DROP";
    case SATURN_IO_AT_HUNG_UP:     return "HUNG UP";
    case SATURN_IO_AT_FAILED:      return "FAILED";
    }
    return "?";
}

const char* saturn_io_at_error_name(saturn_io_at_error_t e)
{
    switch (e) {
    case SATURN_IO_AT_ERR_NONE:        return "none";
    case SATURN_IO_AT_ERR_NO_RESPONSE: return "no response";
    case SATURN_IO_AT_ERR_INIT:        return "init failed";
    case SATURN_IO_AT_ERR_NO_CARRIER:  return "NO CARRIER";
    case SATURN_IO_AT_ERR_BUSY:        return "BUSY";
    case SATURN_IO_AT_ERR_NO_DIALTONE: return "NO DIALTONE";
    case SATURN_IO_AT_ERR_NO_ANSWER:   return "NO ANSWER";
    case SATURN_IO_AT_ERR_ERROR:       return "ERROR";
    case SATURN_IO_AT_ERR_TIMEOUT:     return "timeout";
    }
    return "?";
}

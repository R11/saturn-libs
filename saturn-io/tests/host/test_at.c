/*
 * test_at.c -- host tests for the AT session engine (src/at.c).
 *
 * A scripted modem answers what the engine sends; time advances in 10 ms
 * steps. Each scenario checks the bytes on the wire as well as the outcome.
 */

#include <stdio.h>
#include <string.h>

#include "saturn_io/at.h"

static int failures;

static void check(const char* label, int ok)
{
    printf("%-58s : %s\n", label, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

/* ---- scripted modem ---- */

typedef enum { M_CMD, M_ONLINE, M_OCMD, M_DEAD } mmode_t;  /* M_OCMD: escaped, call still up */

typedef struct {
    uint32_t at;
    char     text[64];
} reply_t;

static struct {
    mmode_t  mode;
    bool     echo;
    int      dcd;
    char     wire[1024];      /* everything the engine sent */
    uint32_t sent_at[64];
    char     sent[64][64];
    int      nsent;
    reply_t  q[32];
    int      nq;
    uint32_t now;
    /* knobs per scenario */
    const char* dial_reply;   /* reply to a dial line, NULL = none */
    const char* init_reply;
    bool     escape_ok;       /* answer +++ with OK after the guard */
    bool     ath_ok;
    bool     drop_dcd_on_ath;
    uint32_t plus_at;
} m;

static void m_reset(mmode_t mode)
{
    memset(&m, 0, sizeof(m));
    m.mode = mode;
    m.escape_ok = true;
    m.ath_ok = true;
    m.drop_dcd_on_ath = true;
    m.init_reply = "OK";
}

static void reply(uint32_t delay, const char* text)
{
    reply_t* r = &m.q[m.nq++];
    r->at = m.now + delay;
    strncpy(r->text, text, sizeof(r->text) - 1);
}

static bool upper_prefix(const char* s, const char* p)
{
    while (*p) {
        char c = *s++;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c != *p++) return false;
    }
    return true;
}

static void m_send(void* user, const char* text)
{
    (void)user;
    strncat(m.wire, text, sizeof(m.wire) - strlen(m.wire) - 1);
    if (m.nsent < 64) {
        strncpy(m.sent[m.nsent], text, 63);
        m.sent_at[m.nsent++] = m.now;
    }
    if (m.mode == M_DEAD) return;

    if (m.mode == M_ONLINE) {
        if (strcmp(text, "+++") == 0) { m.plus_at = m.now; if (m.escape_ok) reply(1000, "\r\nOK\r\n"); m.mode = M_OCMD; }
        else reply(30, text);                       /* far end echoes data */
        return;
    }
    if (strcmp(text, "+++") == 0) return;           /* no escape in command mode */
    if (m.mode == M_OCMD) {                         /* only ATH ends the call; the rest is OK */
        if (upper_prefix(text, "ATH")) {
            if (m.ath_ok) reply(20, "\r\nOK\r\n");
            if (m.drop_dcd_on_ath) { m.dcd = 0; m.mode = M_CMD; }
        } else if (upper_prefix(text, "AT")) {
            reply(20, "\r\nOK\r\n");
        }
        return;
    }
    if (m.echo) reply(1, text);
    if (upper_prefix(text, "ATH")) {
        if (m.ath_ok) reply(20, "\r\nOK\r\n");
        if (m.drop_dcd_on_ath) m.dcd = 0;
        return;
    }
    if (upper_prefix(text, "ATA")) return;          /* scenario supplies CONNECT */
    if (strstr(text, "DT")) {
        if (m.dial_reply) reply(200, m.dial_reply);
        if (m.dial_reply && strstr(m.dial_reply, "CONNECT")) m.dcd = 1;   /* DCD before CONNECT */
        return;
    }
    if (upper_prefix(text, "AT ") || upper_prefix(text, "AT&")) {
        if (m.init_reply) { reply(20, "\r\n"); reply(21, m.init_reply); reply(22, "\r\n"); }
        return;
    }
    if (upper_prefix(text, "AT")) reply(20, "\r\nOK\r\n");
}

static int m_carrier(void* user) { (void)user; return m.dcd; }

static saturn_io_at_t at;
static const saturn_io_at_io_t io = { m_send, m_carrier, 0 };
static char app[256];
static int  napp;

/* Run until done or `limit_ms` passes; bytes not taken by the engine go to app[]. */
static void run(uint32_t limit_ms, bool stop_online)
{
    uint32_t end = m.now + limit_ms;
    while (m.now < end) {
        for (int i = 0; i < m.nq; i++) {
            if (m.q[i].at <= m.now) {
                for (const char* p = m.q[i].text; *p; p++) {
                    if (!saturn_io_at_feed(&at, (uint8_t)*p, m.now) && napp < 255)
                        app[napp++] = *p;
                }
                memmove(&m.q[i], &m.q[i + 1], sizeof(m.q[0]) * (size_t)(m.nq - i - 1));
                m.nq--;
                i--;
            }
        }
        saturn_io_at_step(&at, m.now);
        if (stop_online && !saturn_io_at_busy(&at) && m.nq == 0) break;
        m.now += 10;
    }
    app[napp] = '\0';
}

static void start(saturn_io_at_role_t role, const char* number)
{
    saturn_io_at_params_t p;
    memset(&p, 0, sizeof(p));
    p.role = role;
    p.number = number;
    napp = 0;
    saturn_io_at_start(&at, &p, &io, m.now);
}

static int sent_index(const char* text)
{
    for (int i = 0; i < m.nsent; i++) if (strcmp(m.sent[i], text) == 0) return i;
    return -1;
}

/* ---- scenarios ---- */

static void test_classify(void)
{
    static const struct { const char* line; saturn_io_modem_result_t r; } t[] = {
        { "OK", SATURN_IO_MODEM_OK },
        { "CONNECT", SATURN_IO_MODEM_CONNECT },
        { "CONNECT 115200", SATURN_IO_MODEM_CONNECT },
        { "RING", SATURN_IO_MODEM_RING },
        { "NO CARRIER", SATURN_IO_MODEM_NO_CARRIER },
        { "ERROR", SATURN_IO_MODEM_ERROR },
        { "BUSY", SATURN_IO_MODEM_BUSY },
        { "NO DIALTONE", SATURN_IO_MODEM_NO_DIALTONE },
        { "NO DIAL TONE", SATURN_IO_MODEM_NO_DIALTONE },
        { "NO ANSWER", SATURN_IO_MODEM_NO_ANSWER },
        { "0", SATURN_IO_MODEM_OK },
        { "1", SATURN_IO_MODEM_CONNECT },
        { "2", SATURN_IO_MODEM_RING },
        { "3", SATURN_IO_MODEM_NO_CARRIER },
        { "4", SATURN_IO_MODEM_ERROR },
        { "6", SATURN_IO_MODEM_NO_DIALTONE },
        { "7", SATURN_IO_MODEM_BUSY },
        { "8", SATURN_IO_MODEM_NO_ANSWER },
        { "10", SATURN_IO_MODEM_CONNECT },
        { "at", SATURN_IO_MODEM_UNKNOWN },
        { "+++at", SATURN_IO_MODEM_UNKNOWN },
        { "+++ATH", SATURN_IO_MODEM_UNKNOWN },
        { "ata", SATURN_IO_MODEM_UNKNOWN },
        { "AT &D0&Q6&S1E0V1&C1W2s7=30\\N3X1", SATURN_IO_MODEM_UNKNOWN },
        { "ATS91=15S92=15DT#123#", SATURN_IO_MODEM_UNKNOWN },
        { "MAC-HELLO", SATURN_IO_MODEM_UNKNOWN },
        { "12x", SATURN_IO_MODEM_UNKNOWN },
    };
    int bad = 0;
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        if (saturn_io_at_classify(t[i].line) != t[i].r) {
            printf("  classify(\"%s\") = %d, want %d\n", t[i].line,
                   (int)saturn_io_at_classify(t[i].line), (int)t[i].r);
            bad++;
        }
    }
    check("classify: text, numeric, echo and garbage lines", bad == 0);
}

static void test_dial_ok(void)
{
    m_reset(M_CMD);
    m.echo = true;
    m.dial_reply = "\r\nCONNECT 115200\r\n\x01\x05HELLO";
    start(SATURN_IO_AT_ROLE_DIAL, "#10*0*0*22#");
    run(60000, true);
    check("dial: ONLINE after CONNECT", at.state == SATURN_IO_AT_ONLINE);
    check("dial: resync answered by 'at', no escape sent", sent_index("+++") < 0 && sent_index("at\r") == 0);
    check("dial: ath0 before init (retail)", sent_index("ath0\r") == 1);
    check("dial: retail init line", sent_index(SATURN_IO_AT_DIAL_INIT "\r") == 2);
    check("dial: retail dial line", sent_index("ATS91=15S92=15DT#10*0*0*22#\r") == 3);
    check("dial: bytes after CONNECT reach the app (LF swallowed)",
          napp == 7 && app[0] == 1 && app[1] == 5 && memcmp(app + 2, "HELLO", 5) == 0);
}

static void test_dial_results(void)
{
    static const struct { const char* reply; saturn_io_at_error_t e; const char* name; } t[] = {
        { "\r\nBUSY\r\n",        SATURN_IO_AT_ERR_BUSY,        "dial: BUSY" },
        { "\r\nNO CARRIER\r\n",  SATURN_IO_AT_ERR_NO_CARRIER,  "dial: NO CARRIER" },
        { "\r\nNO DIALTONE\r\n", SATURN_IO_AT_ERR_NO_DIALTONE, "dial: NO DIALTONE" },
        { "\r\nNO ANSWER\r\n",   SATURN_IO_AT_ERR_NO_ANSWER,   "dial: NO ANSWER" },
        { "\r\nERROR\r\n",       SATURN_IO_AT_ERR_ERROR,       "dial: ERROR" },
        { "\r\n7\r",             SATURN_IO_AT_ERR_BUSY,        "dial: numeric 7 (BUSY)" },
    };
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        m_reset(M_CMD);
        m.dial_reply = t[i].reply;
        start(SATURN_IO_AT_ROLE_DIAL, "#123#");
        run(60000, true);
        check(t[i].name, at.state == SATURN_IO_AT_FAILED && at.error == t[i].e);
    }
    m_reset(M_CMD);
    m.dial_reply = 0;
    start(SATURN_IO_AT_ROLE_DIAL, "#123#");
    run(60000, true);
    check("dial: silence -> timeout at 40 s", at.state == SATURN_IO_AT_FAILED &&
          at.error == SATURN_IO_AT_ERR_TIMEOUT && m.now >= 40000 && m.now < 41000);
    m_reset(M_CMD);
    start(SATURN_IO_AT_ROLE_DIAL, "");
    check("dial: empty number refused", at.state == SATURN_IO_AT_FAILED);
}

static void test_resync_escape(void)
{
    /* Modem left online: "at" goes to the far end, which echoes it. */
    m_reset(M_ONLINE);
    m.dial_reply = "\r\nCONNECT\r\n";
    start(SATURN_IO_AT_ROLE_DIAL, "#123#");
    run(60000, true);
    int ia = sent_index("at\r"), ip = sent_index("+++");
    check("resync: escape after 'at' times out", ia == 0 && ip == 1);
    check("resync: >=1.5 s silence before +++ (guard)", ip == 1 && m.sent_at[1] - m.sent_at[0] >= 1500);
    check("resync: stale call hung up (ath0) before init", sent_index("ath0\r") == 2 &&
          sent_index(SATURN_IO_AT_DIAL_INIT "\r") == 3);
    check("resync: continues to init and dial", at.state == SATURN_IO_AT_ONLINE);

    m_reset(M_DEAD);
    start(SATURN_IO_AT_ROLE_DIAL, "#123#");
    run(30000, true);
    check("resync: dead modem -> NO_RESPONSE", at.state == SATURN_IO_AT_FAILED &&
          at.error == SATURN_IO_AT_ERR_NO_RESPONSE && m.now <= SATURN_IO_AT_RESYNC_BUDGET_MS + 3100);

    m_reset(M_CMD);
    m.init_reply = "ERROR";
    start(SATURN_IO_AT_ROLE_DIAL, "#123#");
    run(30000, true);
    check("init: ERROR -> INIT failure", at.state == SATURN_IO_AT_FAILED && at.error == SATURN_IO_AT_ERR_INIT);
}

static void test_wait_dreampi(void)
{
    m_reset(M_CMD);
    m.dial_reply = "\r\nCONNECT\r\n";
    m.dcd = 1;
    start(SATURN_IO_AT_ROLE_WAIT, "#023#");
    run(3000, false);
    check("wait: one-line retail init + DT", sent_index(SATURN_IO_AT_WAIT_INIT "DT#023#\r") == 2);
    check("wait: local CONNECT is not the call", at.state == SATURN_IO_AT_WAIT_RING && at.local_connect);

    reply(0, "\r\nCONNECT\r\n");
    run(1000, false);
    check("wait: CONNECT without RING still waits", at.state == SATURN_IO_AT_WAIT_RING);

    reply(2000, "RING\r\nCONNECT\r\nMAC-HELLO\r\n");
    run(4000, true);
    check("wait: RING answered with ata", sent_index("ata\r") == 3);
    check("wait: remote CONNECT -> ONLINE", at.state == SATURN_IO_AT_ONLINE);
    check("wait: peer data after CONNECT reaches the app", strcmp(app, "MAC-HELLO\r\n") == 0);
}

static void test_wait_dcd_drop(void)
{
    m_reset(M_CMD);
    m.dial_reply = "\r\nCONNECT\r\n";
    m.dcd = 1;
    start(SATURN_IO_AT_ROLE_WAIT, "#023#");
    run(3000, false);
    m.dcd = 0;
    run(100, false);
    check("wait: DCD falls while waiting for RING -> NO CARRIER",
          at.state == SATURN_IO_AT_FAILED && at.error == SATURN_IO_AT_ERR_NO_CARRIER);

    m_reset(M_CMD);
    m.dial_reply = "\r\nCONNECT\r\n";
    m.dcd = 1;
    start(SATURN_IO_AT_ROLE_WAIT, "#023#");
    run(3000, false);
    reply(0, "\r\nNO CARRIER\r\n");
    run(100, false);
    check("wait: NO CARRIER text while waiting -> NO CARRIER",
          at.state == SATURN_IO_AT_FAILED && at.error == SATURN_IO_AT_ERR_NO_CARRIER);
}

static void test_wait_phone_line(void)
{
    m_reset(M_CMD);
    start(SATURN_IO_AT_ROLE_WAIT, 0);
    run(3000, false);
    check("wait (line): init alone, then WAIT_RING",
          sent_index(SATURN_IO_AT_WAIT_INIT "\r") == 2 && at.state == SATURN_IO_AT_WAIT_RING);
    reply(0, "\r\nRING\r\n");
    run(100, false);
    check("wait (line): RING -> ata", at.state == SATURN_IO_AT_ANSWERING && sent_index("ata\r") == 3);
    reply(500, "\r\nCONNECT 28800\r\n");
    run(1000, true);
    check("wait (line): CONNECT -> ONLINE", at.state == SATURN_IO_AT_ONLINE);

    m_reset(M_CMD);
    saturn_io_at_params_t p;
    memset(&p, 0, sizeof(p));
    p.role = SATURN_IO_AT_ROLE_WAIT;
    p.timeout_ms = 5000;
    saturn_io_at_start(&at, &p, &io, m.now);
    run(20000, true);
    check("wait (line): no RING -> timeout at timeout_ms", at.state == SATURN_IO_AT_FAILED &&
          at.error == SATURN_IO_AT_ERR_TIMEOUT && m.now < 9000);
}

static void go_online(void)
{
    m_reset(M_CMD);
    m.dial_reply = "\r\nCONNECT\r\n";
    start(SATURN_IO_AT_ROLE_DIAL, "#123#");
    run(10000, true);
    m.mode = M_ONLINE;
    m.dcd = 1;
    m.nsent = 0;
}

static void test_hangup(void)
{
    go_online();
    saturn_io_at_hangup(&at, m.now);
    run(20000, true);
    check("hangup: at, +++, ath0 in order",
          sent_index("at\r") == 0 && sent_index("+++") == 1 && sent_index("ath0\r") == 2);
    check("hangup: +++ after >=1.5 s silence", m.sent_at[1] - m.sent_at[0] >= 1500);
    check("hangup: ath0 only after the escape OK (guard after)", m.sent_at[2] - m.plus_at >= 1000);
    check("hangup: HUNG_UP with DCD dropped", at.state == SATURN_IO_AT_HUNG_UP && at.dcd_dropped);

    go_online();
    m.drop_dcd_on_ath = false;
    saturn_io_at_hangup(&at, m.now);
    run(20000, true);
    check("hangup: DCD stays up -> HUNG_UP, dcd_dropped false",
          at.state == SATURN_IO_AT_HUNG_UP && !at.dcd_dropped);

    go_online();
    m.ath_ok = false;
    m.drop_dcd_on_ath = false;
    saturn_io_at_hangup(&at, m.now);
    run(30000, true);
    int n = 0;
    for (int i = 0; i < m.nsent; i++) if (strcmp(m.sent[i], "ath0\r") == 0) n++;
    check("hangup: unanswered ath0 retried twice then FAILED",
          n == 2 && at.state == SATURN_IO_AT_FAILED && at.error == SATURN_IO_AT_ERR_NO_RESPONSE);

    m_reset(M_CMD);
    m.dcd = 0;
    saturn_io_at_hangup(&at, m.now);
    run(10000, true);
    check("hangup: from command mode needs no escape",
          sent_index("+++") < 0 && at.state == SATURN_IO_AT_HUNG_UP);
}

int main(void)
{
    test_classify();
    test_dial_ok();
    test_dial_results();
    test_resync_escape();
    test_wait_dreampi();
    test_wait_dcd_drop();
    test_wait_phone_line();
    test_hangup();

    if (failures == 0) {
        printf("\nAll checks passed.\n");
        return 0;
    }
    printf("\n%d check(s) failed.\n", failures);
    return 1;
}

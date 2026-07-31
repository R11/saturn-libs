/*
 * test_smpc_timeout.c -- host-side unit test
 *
 * Covers the SMPC bounded-wait failure path.
 *
 * On a host build, saturn_io/uart.h maps the two SMPC registers to plain
 * storage instead of SH-2 physical addresses (see the !__SATURN__ block
 * in that header). Nothing clears the status flag afterwards, so a host
 * build behaves exactly like a machine whose SMPC never acknowledges the
 * NetLink power commands -- Beetle Saturn / mednafen, for instance. That
 * is the case that used to spin forever inside saturn_smpc_command().
 *
 * Every assertion below therefore doubles as a liveness test: if the
 * bounded waits regress to unbounded ones, this binary hangs and the
 * pytest wrapper's timeout fails the suite.
 *
 * No UART register access happens on any path exercised here: each entry
 * point must give up at the SMPC stage, before touching the A-bus window
 * (which would fault on a host).
 */

#include <stdio.h>
#include <string.h>

#include "saturn_io/net.h"
#include "saturn_io/uart.h"

static void on_frame(const uint8_t* p, uint16_t len, void* user) {
    (void)p; (void)len; (void)user;
}

static int failures;

static void check(const char* label, int ok) {
    printf("%-46s : %s\n", label, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

static void check_status(const char* label, saturn_io_status_t got,
                         saturn_io_status_t want) {
    int ok = (got == want);
    printf("%-46s : %s (got=%d, want=%d)\n", label, ok ? "PASS" : "FAIL",
           (int)got, (int)want);
    if (!ok) failures++;
}

int main(void) {
    saturn_io_config_t cfg;

    /* ---- Layer 1: the SMPC primitives themselves ---- */

    /* SF is stuck set after the first command, so both the ready wait and
     * the completion wait must terminate on their iteration cap. */
    check("smpc_command returns false on stuck SF",
          saturn_smpc_command(SATURN_SMPC_CMD_NEON) == false);

    check("smpc_responding false once SF is stuck",
          saturn_smpc_responding() == false);

    check("smpc_enable returns false (no hang)",
          saturn_netlink_smpc_enable() == false);

    check("smpc_disable returns false (no hang)",
          saturn_netlink_smpc_disable() == false);

    /* ---- Layer 2: presence pre-flight ---- */

    check("is_modem_present false without hardware",
          saturn_io_is_modem_present() == false);

    /* Repeatable, and still cheap the second time. */
    check("is_modem_present is repeatable",
          saturn_io_is_modem_present() == false);

    /* ---- Layer 3: blocking connect propagates the distinct error ---- */

    cfg = (saturn_io_config_t)SATURN_IO_DEFAULTS;
    cfg.on_frame    = on_frame;
    cfg.dial_number = "5551234";
    check_status("init succeeds (no hardware access)",
                 saturn_io_init(&cfg), SATURN_IO_OK);

    check_status("connect reports SMPC timeout, not NO_MODEM",
                 saturn_io_connect(), SATURN_IO_ERR_SMPC_TIMEOUT);

    check("connect left state = ERROR",
          saturn_io_get_state() == SATURN_IO_STATE_ERROR);

    /* ---- Layer 4: async connect propagates it too ---- */

    check_status("connect_start arms",
                 saturn_io_connect_start(), SATURN_IO_OK);

    saturn_io_connect_tick_result_t tr = saturn_io_connect_tick();
    check("first tick fails with TICK_ERR_SMPC_TIMEOUT",
          tr == SATURN_IO_TICK_ERR_SMPC_TIMEOUT);

    check("tick result is sticky",
          saturn_io_connect_tick() == SATURN_IO_TICK_ERR_SMPC_TIMEOUT);

    /* ---- Diagnostics ---- */

    check("status_name has text for SMPC timeout",
          strcmp(saturn_io_status_name(SATURN_IO_ERR_SMPC_TIMEOUT),
                 "Unknown error") != 0);

    /* saturn_io_shutdown() now returns even with SMPC wedged (its
     * power-off is bounded). Reaching the next line at all is the
     * assertion. */
    saturn_io_shutdown();
    check("shutdown returns with SMPC wedged", 1);

    if (failures == 0) {
        printf("\nAll checks passed.\n");
        return 0;
    }
    printf("\n%d check(s) failed.\n", failures);
    return 1;
}

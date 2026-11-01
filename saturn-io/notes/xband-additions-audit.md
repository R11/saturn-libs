# XBAND additions audit (2026-11-01)

These are the library additions from `claude/xband-parity` (2e61e57), `claude/xband-handover` (6c4fd25) and `claude/front-door-menu` (ba45645), checked against `main` (8c31ea4). The result is the series on `claude/io-audit`. Each commit message has the reasoning and evidence for its row.

Verdicts: **a** = a general modem/NetLink feature that stays in the library; **b** = app-specific, belongs in the switchboard; **c** = dead or duplicate, deleted.

| Item | Verdict | Reason | Consumers |
|---|---|---|---|
| `saturn_uart_flush_rx` bounded to 1024 reads | a | Without a modem, open bus keeps DR set and the old loop hung forever | every consumer |
| IER bit names in `uart.h` | a | Shared by net.c and the examples | net.c, dialtest |
| `SATURN_UART_IER_RDA` private define in net.c | c | Duplicated `uart.h` | none |
| `SATURN_UART_TEST_HOOKS` + `test_default_path` | a | Host test only, compiled out otherwise; pins main's default byte stream | host tests |
| AT engine `at.h` / `at.c` | a | A pure Hayes session state machine; the retail strings are only defaults | XBAND profile, switchboard (`SATURN_IO_AT_DIAL_INIT/DIAL_PREFIX/WAIT_INIT/CMD_MAX`) |
| `saturn_io_modem_result_t` moved to `at.h` | a | Same values, shared by both layers | net.c, at.c |
| `SATURN_IO_MODEM_BAUD_14400` | c | Unused, and duplicates `SATURN_UART_DIVISOR_RETAIL` | none |
| Retail primitives in `uart.h` (`smpc_enable_retail`, `init_retail`, `settle`, `dcd`, `retail_quirk`) | a | NetLink hardware access as the retail driver does it | XBAND profile, dialtest |
| `-DSATURN_NETLINK_QUIRK_VALUE` override | c | Replaced by the per-UART `retail_quirk` | none |
| Uninitialised `probe` structs (`retail_quirk` was stack garbage) | bug, fixed | The default path could write 0x00 instead of 0xFF; the host hooks hide the quirk write | every consumer |
| `SATURN_IO_PROFILE_XBAND`, `init_string`, `clock_ms`, BIOS IRQ path, `irq_count`/`line_errors`, `saturn_io_get_at` | a | Opt-in; the default stays main's | switchboard, modem-roles |
| connect_async XBAND states | a | The same profile, one step per tick | XBAND async users |
| Default-profile `ATH0` before ATZ (blocking + async step) | c | Unreachable in the default profile: there's no escape, and ATZ already drops a command-mode call. It was the only difference from main | none |
| Second `check_carrier` forward declaration; transport check in `xb_reconnect_internal` | c | Duplicates | none |
| `saturn_io_read_raw` / `write_raw` / `modem_dcd` | a | Unframed link access for programs with their own wire protocol | switchboard |
| `saturn_io_handover()` | a | Hands a live call to another driver without dropping it | switchboard |
| `saturn_io_open` / `online` / `release` (split out of 0e8778a) | a | Attach to a powered modem, possibly holding a call, without power-cycling it. They know nothing about any daemon | switchboard |
| `#include "at.c"` in net.c | a | Consumers that list only net.c and connect_async.c need no new source file | save-manager, lgse, joengine fork |
| `tools/netlink_peer.py` | a | Test tool: plays the far end through upstream netlink.py | modem-roles bench |
| `examples/modem-roles`, `examples/netlink-dialtest` (+ MGLs) | a | Library test ROMs with no app logic | bench |
| `saturn-io/front-door/` (main.c, nlc, xos_launch, mkdisc, rig/, notes) | b | App code; already in `apps/switchboard`. Deleted here, nothing copied | switchboard |
| AT*NL daemon contract (`AT*NLV?/NLS?/NLG=/NLN=`, held-call re-attach) | b | App protocol over raw I/O; lives in switchboard `nlc.c` | switchboard |

## Default behaviour vs main

- Register trace from `test_default_path` (dial, answer, async dial), built against main's sources and against this branch, using the same test hooks: identical, 587 RLE lines.
- save-manager, with saturn-bup overlaid from `claude/saturn-bup-list-and-meta`: identical diagnostics on main and on this branch. Every object compiles; the link fails the same way on both (missing SGL work-area symbols).
- lgse's flags (`SATURN_SMPC_WAIT_ITERS=900`): net.c, connect_async.c, lgse_smpc.c and lgse_tm.c compile warning-free on both.
- lobby doesn't compile saturn-io.
- examples/hello fails to link the same way on both (29 SGL symbols).

## Consumer assumptions

- Brace-initialise or zero `saturn_uart16550_t`; `retail_quirk` nonzero means the 0x00 quirk write.
- `saturn_io_open()` is XBAND-only. `saturn_io_init()` still requires a dial number in `MODE_DIAL`, so open-only callers use `MODE_ANSWER`.
- `handover()` and `release()` don't fire `on_state`.
- `read_raw` and `poll` both consume the same RX bytes, so don't mix them.
- The XBAND glue in net.c has no host coverage beyond `open`/`online`/`release`. The engine has its own tests, and the profile was verified on MiSTer only, never on a real Saturn and NetLink.

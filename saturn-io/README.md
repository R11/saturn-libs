# saturn-io

A small, reusable Saturn library for getting a homebrew game onto the
internet via the Sega NetLink modem.

It bundles the bottom layers every NetLink project has to re-write:

- **UART 16550 driver** for the NetLink's A-bus modem, including the
  SMPC `NEON`/`NEOFF` power commands and the undocumented
  `0x2582503D` post-access quirk required on real hardware.  Every SMPC
  handshake is bounded, so a machine without a working NetLink SMPC
  fails fast instead of hanging (see *Modem presence and SMPC*).
- **AT modem layer** (default profile: `ATZ`/`ATE0`/`ATX3`/`ATV1`,
  dial, hangup, auto-baud probing at 9600/19200/4800/2400).
- **XBAND profile** (opt-in, `cfg.profile = SATURN_IO_PROFILE_XBAND`):
  the retail XBAND NetLink driver's power-up order, UART init at 14400
  and AT policy, through the AT session engine in `saturn_io/at.h`
  (`at`/`+++` resync, `ath0`, the retail Dial and Wait init strings,
  RING answering with `ata`, hang-up with a DCD check). The engine is
  a pure state machine, host-tested in `tests/host/test_at.c`.
- **Byte-stream transport abstraction** (`saturn_io_transport_t`
  function pointers) so games that want to swap the UART for another
  backend later have a clean seam.  Supply a transport in the config
  to skip modem detect/probe/dial entirely.
- **Length-prefixed frame reassembly** (`[LEN_HI][LEN_LO][payload]`,
  max 128-byte payloads, no assumptions about payload contents).
- **Python bridge** (`tools/bridge.py`) that answers a USB modem (or
  accepts a TCP connection in `--mock` mode) and relays bytes to your
  game server.
- **Hello example** (`examples/hello/`) that dials, sends "hello",
  and prints any echo it receives.
- **modem-roles example** (`examples/modem-roles/`), an unattended ROM
  that cycles Dial and Wait, polled and IRQ, in the XBAND profile against
  a DreamPi-style daemon; `tools/netlink_peer.py` plays the far end.
- **netlink-dialtest** (`examples/netlink-dialtest/`), a bring-up ROM
  that probes the UART by polling and by interrupt and shows raw
  register reads.

It is intentionally protocol-agnostic: the library delivers raw framed
payloads to your callback and transmits raw framed payloads from your
send calls.  Whatever protocol your game wants to ride on top (SCP,
rollback inputs, chat, save-state sync, you name it) lives entirely
in your consumer code.

## Three-step integration

### 1. Add the include path and source

In your game's `Makefile`:

```make
LIB_SATURN_IO = /path/to/saturn-libs/saturn-io
CCFLAGS += -I$(LIB_SATURN_IO)/include
CCFLAGS += -I$(LIB_SATURN_IO)/src     # for saturn_io_internal.h
SRCS    += $(LIB_SATURN_IO)/src/net.c

# Optional extras (add only what you use):
SRCS    += $(LIB_SATURN_IO)/src/connect_async.c   # non-blocking connect
SRCS    += $(LIB_SATURN_IO)/src/matchmaking.c     # matchmake helper
```

No static archive to build; just let your existing SH-2 toolchain
compile the library sources alongside your app objects (see
`examples/hello/Makefile` for a working reference).

### 2. Hook up your callback

```c
#include <saturn_io/net.h>

static void on_frame(const uint8_t* payload, uint16_t len, void* user)
{
    /* payload[0] is yours.  Dispatch to your protocol however you like. */
}
```

### 3. Init, connect, send, poll

```c
saturn_io_config_t cfg = SATURN_IO_DEFAULTS;
cfg.dial_number = "#555#";            /* whatever your bridge answers --
                                         the placeholder "0000000" is
                                         now rejected by init() */
cfg.on_frame    = on_frame;

saturn_io_init(&cfg);             /* validates config only -- no hardware */
saturn_io_connect();              /* blocks: power on / detect / probe / dial */

/* Send a frame -- library prepends the [LEN_HI][LEN_LO] header. */
static const uint8_t msg[] = { 'h', 'i' };
saturn_io_send(msg, sizeof(msg));

while (1) {
    slSynch();
    saturn_io_poll();             /* call every frame */
}
```

For frame-locked engines (Jo Engine, any game wanting to render during
dial), the non-blocking variant drives the connect state machine from
the main loop:

```c
saturn_io_connect_start();
while (1) {
    slSynch();
    saturn_io_connect_tick_result_t t = saturn_io_connect_tick();
    if (t == SATURN_IO_TICK_OK) break;
    if (t != SATURN_IO_TICK_IN_PROGRESS) { /* handle error */ break; }
    /* ... render "connecting..." ... */
}
```

That's the whole API surface you need for a basic online game.  See
`include/saturn_io/net.h` for the full API (state reporting,
stats, DCD monitoring, IRQ-driven RX, manual reconnect, TX buffering,
heartbeat pings, advanced AT command access) and
`include/saturn_io/matchmaking.h` for the pre-game matchmaking
helper.

## Modem presence and SMPC

Powering the NetLink on means asking the SMPC to run command `0x0A`
(`NEON`) and waiting for it to clear its status flag.  Some machines
never clear it -- most notably Beetle Saturn / mednafen, which does not
model the NetLink SMPC commands at all.

Every SMPC wait in `uart.h` is bounded by `SATURN_SMPC_WAIT_ITERS`
(default `2000000`, a busy-wait *iteration count*, not wall clock --
roughly half a second on a Saturn SH-2, and orders of magnitude more
than any real SMPC command needs).  On timeout:

- `saturn_smpc_command()`, `saturn_netlink_smpc_enable()` and
  `saturn_netlink_smpc_disable()` return `false` instead of spinning
  forever.  They are `static inline` and took no parameters before, so
  existing callers that ignore the new return value still compile.
- `saturn_io_connect()` returns the new `SATURN_IO_ERR_SMPC_TIMEOUT`
  and stops before UART detection, rather than probing an unpowered
  A-bus and reporting a misleading `ERR_NO_MODEM` seconds later.
- `saturn_io_connect_tick()` returns the matching new
  `SATURN_IO_TICK_ERR_SMPC_TIMEOUT` on its first tick.
- `saturn_io_shutdown()` still returns (its power-off is best-effort).

Both new enumerators are appended at the end of their enums, so the
numeric values of the existing ones are unchanged.

To decide whether to even offer an online mode, use the pre-flight:

```c
if (saturn_io_is_modem_present()) {
    /* show the "Online" menu entry */
}
```

`saturn_io_is_modem_present()` does a bounded SMPC liveness check first
and returns `false` immediately if SF never clears, without touching a
single UART register.  If SMPC is alive it powers the modem on and looks
for a 16550 at 0x25895001 (stride 4) only.  It never probes baud rates and never
dials, and it caches a detected UART so a following `saturn_io_connect()`
skips detection.  It does not require `saturn_io_init()`, but
`saturn_io_init()` and `saturn_io_shutdown()` clear the cache.

Detection reads LSR, IIR, LCR and MCR first and writes nothing (not even
the scratch-register test) unless they read like a 16550.  When nothing
answers at all after power-up, the XBAND profile stops polling after
`SATURN_IO_ABSENT_MS` (250 ms) instead of 3 s, and the default profile
skips its second, extended-settle pass.  Other windows are probed only
when listed in `cfg.advanced.extra_uart_addrs`; the windows older
versions scanned by default are in `saturn_io_unconfirmed_uart_addrs`.
Never list an address in A-bus CS0/CS1 (0x22000000-0x24FFFFFF): a RAM
or backup-RAM cartridge lives there.

To detect behind a running menu instead of blocking, step the detector
once a frame on any millisecond clock, then open at the window it found:

```c
saturn_io_detect_t det;
saturn_io_detect_begin(&det, now_ms, NULL, 0);
saturn_io_detect_power_on(&det, now_ms);   /* SMPC: before pad reads start */

/* each frame */
switch (saturn_io_detect_step(&det, now_ms)) {
case SATURN_IO_DETECT_PRESENT:   /* saturn_io_init(&cfg); saturn_io_open_at(&det.addr); */
case SATURN_IO_DETECT_ABSENT:    /* stop stepping */
case SATURN_IO_DETECT_PENDING:   break;
}
```

The blocking paths (XBAND `saturn_io_open()`, `saturn_io_connect()`,
`saturn_io_is_modem_present()`, and the async connect) run the same step.

## End-to-end testing without hardware

```bash
# Terminal 1 -- TCP echo server on the default port.
python3 tools/echo_server.py

# Terminal 2 -- bridge in mock mode, relaying mock port 2337 to the echo.
python3 tools/bridge.py --mock --server 127.0.0.1:4821

# Terminal 3 -- point a Saturn emulator's NetLink at 127.0.0.1:2337
# and boot examples/hello/build/hello.iso.  "hello" goes out, comes back,
# your on_frame fires.
```

## Building the hello example

```bash
# From the saturn-io/ subdir of this repo:
make example
```

The `examples/hello/Makefile` targets a standard SH-2 GCC + SGL
layout. If you don't have an SH-2 toolchain locally, the
[saturn-tools](https://github.com/R11/saturn-tools) repo ships a
Docker-based SDK (`saturn/sdk/docker-saturn-build.sh`) you can point
at `saturn-io/examples/hello/`.

## Layout

```
saturn-io/
  include/saturn_io/
    uart.h            # 16550 driver + SMPC power + post-access quirk
    modem.h           # AT commands / probe / dial / hangup
    transport.h       # saturn_io_transport_t function-pointer interface
    framing.h         # generic [LEN_HI][LEN_LO][payload] reassembly
    net.h             # public API (init/connect/poll/send/...)
    matchmaking.h     # dial-server / post-game-id / opponent round-trip
  src/
    net.c             # main library TU
    connect_async.c   # non-blocking connect state machine
    matchmaking.c     # saturn_io_matchmake()
    saturn_io_internal.h  # private shared header (do not install)
  tools/
    bridge.py         # modem-to-TCP relay, with --mock/--direct/--server
    echo_server.py    # minimal TCP echo for round-trip tests
    test_bridge.py    # pytest suite (no hardware needed)
  tests/
    host/             # host-buildable C unit tests (no Saturn needed)
    test_host_binaries.py  # pytest glue around the host binaries
  examples/hello/
    main.c            # dial + send hello + print echo
    Makefile          # SH-2 ROM build
  Makefile            # library-only sanity build + `make example`
  README.md
```

## What this library is NOT

- **Not a protocol library.**  No SCP, no chat framing, no rollback
  input bookkeeping.  Bring your own; byte 0 of the payload is yours.
- **Not a DreamPi client.**  A DreamPi-targeting transport fits cleanly
  on top of the `saturn_io_transport_t` shape (and the config's
  `transport` override is wired for exactly this), but this first cut
  ships the UART + Python-bridge path only.  DreamPi integration is
  out of scope here — see the original
  [eaudunord/Netlink](https://github.com/eaudunord/Netlink) project.
- **Not a Sega XMP SDK wrapper.**  The Hitachi-COFF / GCC-ELF toolchain
  mismatch that blocks XMP is a separate, deferred problem.  This
  library talks to the 16550 directly.

## Layer

L1 Saturn-specific.  Uses SH-2 register access, SMPC commands, and
SGL.  There are no cross-platform shims or mock builds of the C code
-- the mock story lives entirely on the PC side in
`tools/bridge.py --mock`.

The one concession to host builds is in `uart.h`: when `__SATURN__` is
not defined, the two SMPC register *addresses* resolve to plain storage
so `tests/host/` can link at all.  The handshake logic is identical on
both paths, and nothing on the host side emulates a working SMPC -- the
flag is never cleared, so a host build always exercises the timeout
path.  That is deliberate: `tests/host/test_smpc_timeout.c` is the
regression guard against the unbounded spin coming back.

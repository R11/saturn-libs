#!/usr/bin/env python3
"""
Play a far-end Saturn on this machine through upstream DreamPi netlink.py
(its own serial_poll on a pty): place or answer a direct call, greet with
"MAC-HELLO\\r\\n", then echo every byte back.

  netlink_peer.py --vendor DIR [--dial NUMBER] [--log FILE]

--vendor is the directory holding upstream netlink.py (and pylib/ with
pyserial), e.g. Saturn_NetLink/netlink/bridge/vendor. --dial defaults to
"0" (wait for a direct call on TCP 65432); "#10*0*0*60#" calls 10.0.0.60.
On macOS run it with /usr/bin/python3 (Local Network permission).
"""

import argparse
import os
import socket
import sys
import threading
import time
import tty

IDLE_HANGUP_S = 10


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--vendor", required=True)
    ap.add_argument("--dial", default="0")
    ap.add_argument("--log", default="/tmp/netlink_peer.log")
    args = ap.parse_args()

    sys.path.insert(0, args.vendor)
    sys.path.append(os.path.join(args.vendor, "pylib"))
    import netlink  # noqa: E402
    import serial  # noqa: E402

    # Upstream opens the port with rtscts=True; on a macOS pty tcdrain() never returns.
    serial.Serial.flush = lambda self: None
    # Upstream binds TCP 65432 without SO_REUSEADDR.
    bind = socket.socket.bind

    def reuse_bind(self, addr):
        self.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        return bind(self, addr)

    socket.socket.bind = reuse_bind

    log = open(args.log, "a", buffering=1)

    def say(msg):
        line = "%s %s" % (time.strftime("%H:%M:%S"), msg)
        print(line, flush=True)
        log.write(line + "\n")

    master, slave = os.openpty()
    tty.setraw(master)
    tty.setraw(slave)

    class NoModem:
        def __getattr__(self, name):
            return lambda *a, **k: None

    nl = netlink.Netlink(modem=NoModem())
    nl.usb_serial_port = os.ttyname(slave)
    nl.usb_baud = 115200

    def upstream():
        while True:
            try:
                nl.poll()
            except Exception as e:
                say("upstream error: %r" % e)
                nl.mode = "idle"
                nl.reset_serial()
            time.sleep(0.01)

    threading.Thread(target=upstream, daemon=True).start()
    time.sleep(1.0)
    os.set_blocking(master, False)

    def read():
        try:
            return os.read(master, 4096)
        except BlockingIOError:
            return b""

    while True:
        say("ATDT%s" % args.dial)
        nl.state = "starting"
        os.write(master, b"ATDT" + args.dial.encode() + b"\r")
        buf, connected, total = b"", False, 0
        armed = time.time()
        last_rx = time.time()
        while True:
            time.sleep(0.01)
            d = read()
            if not connected:
                buf += d
                if b"CONNECT 1" in buf and b"\n" in buf.split(b"CONNECT 1", 1)[1]:
                    connected = True
                    say("CONNECT")
                    os.write(master, b"MAC-HELLO\r\n")
                    last_rx = time.time()
                elif time.time() - armed > (190 if args.dial == "0" else 65):
                    say("no call; re-arming")
                    break
                continue
            if d:
                last_rx = time.time()
                total += len(d)
                say("RX %d B: %s |%s|" % (len(d), d.hex(" "),
                                         "".join(chr(b) if 32 <= b < 127 else "." for b in d)))
                os.write(master, d)
            elif time.time() - last_rx > IDLE_HANGUP_S:
                # Upstream never notices the far end hanging up; end the call as a modem would.
                say("idle %ds: NO CARRIER (%d B echoed)" % (IDLE_HANGUP_S, total))
                os.write(master, b"\r\nNO CARRIER\r\n")
                last_rx = time.time() + 3600
            if nl.state == "netlink_disconnected":
                say("call ended")
                nl.state = "starting"
                time.sleep(2)
                break


if __name__ == "__main__":
    main()

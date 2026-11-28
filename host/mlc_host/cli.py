"""mlc: host tool for the Mini Link Controller.

    mlc bridge ping  --port COM4
    mlc bridge stats --port COM4
    mlc bridge echo  --port COM4 --bytes 1048576     # needs the FPGA echo firmware on the far side
    mlc bridge faults --port COM4 --flip-ppm 1000 --drop-ppm 0 --seed 7

The configure / manage / monitor commands for the board arrive with mlc_api.h (Milestone 4).
"""
from __future__ import annotations

import argparse
import random
import sys
import time

from .bridge import BOTH, Bridge, safe_payload

VERSION = "0.2.0"


def _open(args) -> Bridge:
    return Bridge(args.port, args.vcp_baud)


def cmd_ping(args) -> int:
    br = _open(args)
    try:
        v = br.ping()
        print(f"bridge firmware {v >> 16}.{(v >> 8) & 0xFF}.{v & 0xFF} on {args.port}")
    finally:
        br.close()
    return 0


def cmd_stats(args) -> int:
    br = _open(args)
    try:
        s = br.stats()
        for name, d in (("laptop->FPGA", s.to_fpga), ("FPGA->laptop", s.to_pc)):
            print(f"{name:13s} bytes={d.bytes} flips={d.flips} drops={d.drops} "
                  f"rx_ovr={d.rx_overrun} rx_fe={d.rx_framing} ring_full={d.ring_full}")
    finally:
        br.close()
    return 0


def cmd_faults(args) -> int:
    br = _open(args)
    try:
        br.set_faults(args.flip_ppm, args.drop_ppm, args.seed, args.direction)
        print(f"faults set: flip {args.flip_ppm} ppm, drop {args.drop_ppm} ppm, seed {args.seed}, dir {args.direction}")
    finally:
        br.close()
    return 0


def cmd_echo(args) -> int:
    """Send data through the bridge to the FPGA echo task and check every byte that comes back."""
    br = _open(args)
    try:
        br.set_faults(0, 0, 1, BOTH)
        br.zero()
        time.sleep(0.05)
        br.read_available()                           # drop anything left over

        data = safe_payload(args.bytes, random.Random(args.seed))
        sent = got = errors = 0
        last_progress = time.monotonic()
        t0 = time.monotonic()
        next_print = t0 + 1.0
        while got < len(data):
            while sent < len(data) and sent - got < args.inflight:
                n = min(args.chunk, len(data) - sent)
                br.write(data[sent:sent + n])
                sent += n
            rx = br.read_available()
            if rx:
                end = min(got + len(rx), len(data))
                errors += sum(1 for a, b in zip(rx, data[got:end]) if a != b)
                errors += max(0, got + len(rx) - len(data))   # extra bytes count as errors
                got += len(rx)
                last_progress = time.monotonic()
            else:
                time.sleep(0.001)
            now = time.monotonic()
            if now >= next_print:
                print(f"  {got}/{len(data)} bytes, errors {errors}", flush=True)
                next_print = now + 1.0
            if now - last_progress > args.timeout:
                print(f"FAIL: nothing received for {args.timeout} s at {got}/{len(data)} bytes")
                break
        dt = time.monotonic() - t0
        s = br.stats()
    finally:
        br.close()

    ok = (got == len(data)) and errors == 0
    rate = got * 10 / dt if dt > 0 else 0.0
    print(f"echo test: {'PASS' if ok else 'FAIL'} - sent {sent}, received {got}, byte errors {errors}, "
          f"{dt * 1000:.0f} ms ({got / dt / 1000:.1f} kB/s, {rate / 1000:.0f} kbit/s on the wire)")
    print(f"bridge: to FPGA {s.to_fpga.bytes} B (ovr {s.to_fpga.rx_overrun}, fe {s.to_fpga.rx_framing}, "
          f"ring_full {s.to_fpga.ring_full}); to laptop {s.to_pc.bytes} B (ovr {s.to_pc.rx_overrun}, "
          f"fe {s.to_pc.rx_framing}, ring_full {s.to_pc.ring_full})")
    return 0 if ok else 1


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="mlc", description="Mini Link Controller host tool")
    ap.add_argument("--version", action="version", version=f"mlc {VERSION}")
    sub = ap.add_subparsers(dest="group")

    br = sub.add_parser("bridge", help="STM32 bridge / fault injector")
    bsub = br.add_subparsers(dest="cmd", required=True)

    def common(p):
        p.add_argument("--port", required=True, help="bridge serial port, e.g. COM4 or /dev/ttyACM0")
        p.add_argument("--vcp-baud", type=int, default=921600)

    p = bsub.add_parser("ping"); common(p); p.set_defaults(fn=cmd_ping)
    p = bsub.add_parser("stats"); common(p); p.set_defaults(fn=cmd_stats)
    p = bsub.add_parser("faults"); common(p); p.set_defaults(fn=cmd_faults)
    p.add_argument("--flip-ppm", type=int, default=0)
    p.add_argument("--drop-ppm", type=int, default=0)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--direction", type=int, default=BOTH, help="1 = to FPGA, 2 = to laptop, 3 = both")
    p = bsub.add_parser("echo"); common(p); p.set_defaults(fn=cmd_echo)
    p.add_argument("--bytes", type=int, default=262144)
    p.add_argument("--chunk", type=int, default=256)
    p.add_argument("--inflight", type=int, default=1024, help="max bytes sent but not yet echoed")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--timeout", type=float, default=2.0)

    args = ap.parse_args(argv)
    if args.group is None:
        ap.print_help()
        return 0
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())

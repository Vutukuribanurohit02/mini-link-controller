"""mlc: host tool for the Mini Link Controller.

    mlc bridge ping  --port COM4
    mlc bridge stats --port COM4
    mlc bridge echo  --port COM4 --bytes 1048576     # needs the FPGA echo firmware on the far side
    mlc bridge faults --port COM4 --flip-ppm 1000 --drop-ppm 0 --seed 7
    mlc link --port COM4 --sweep --faults 0/0 1000/0 --out results/link_hw.md   # FPGA in link mode ('l')

Configure / manage / monitor the board over the link (board in link mode, key 'L'):
    mlc status  --port COM4                 # version, configuration, health, counters
    mlc health  --port COM4 [--watch 10 --load]
    mlc config  --port COM4 --window 4 [--rto 200]
    mlc stats   --port COM4 [--reset]
    mlc version --port COM4
    mlc dashboard --port COM4               # live charts at http://localhost:8765
    mlc update --port COM4 --image neorv32_exe.bin   # firmware update over the link

Hardware-in-the-loop test (8 scripted fault cases, pass/fail, markdown + JSON report):
    mlc hil --port COM4 --out ../results/week5_hil.md
"""
from __future__ import annotations

import argparse
import random
import sys
import time

from .bridge import BOTH, Bridge, safe_payload
from . import dashboard, hil, linktest, mgmt, update

VERSION = "0.5.0"
ARQ = {"gbn": 0, "sr": 1}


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


def cmd_link(args) -> int:
    """Run the link protocol against the FPGA echo app; prints a markdown table row per run."""
    br = _open(args)
    lines = []
    try:
        br.zero()
        time.sleep(0.05)
        br.read_available()
        sess = linktest.LinkSession(br, rto_ms=args.rto, arq=ARQ[args.arq])
        sess.batch_writes = not args.no_batch
        windows = list(range(1, 9)) if args.sweep else [args.window]
        faults = [tuple(int(x) for x in f.split("/")) for f in args.faults]
        print(linktest.header())
        lines.append(linktest.header())
        failed = False
        for flip, drop in faults:
            linktest.set_faults(br, flip, drop, args.seed)
            for w in windows:
                r = sess.run(w, args.msgs, args.size)
                line = linktest.row(r, flip, drop)
                print(line, flush=True)
                print(f"    laptop CPU during run: {r.cpu_pct:.0f} % of one core; serial writes: {r.writes} "
                      f"({r.writes / r.msgs:.2f} per message)", flush=True)
                lines.append(line)
                failed |= r.errors != 0
        linktest.set_faults(br, 0, 0, 1)
    finally:
        br.close()
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
        print(f"table written to {args.out}")
    print("LINK TEST", "FAIL" if failed else "PASS")
    return 1 if failed else 0


def cmd_bench(args) -> int:
    r = linktest.bench(args.msgs, args.size)
    line_msgs = linktest.LINE_BYTES_PER_S / args.size
    print(f"python link endpoint: {r['us_per_msg_one_end']:.0f} us CPU per message (one end: encode DATA+ACK, decode DATA+ACK)")
    print(f"  -> at most {r['max_msgs_per_s']:.0f} msg/s = {r['max_goodput_kBps']:.1f} kB/s of {args.size}-byte payloads on this machine")
    print(f"  the 625 kbaud line carries at most {line_msgs:.0f} msg/s of payload ({linktest.LINE_BYTES_PER_S / 1000:.1f} kB/s)")
    return 0


# ---------------------------------------------------------------- configure / manage / monitor
def _mgmt(args):
    br = _open(args)
    br.zero()
    br.read_available()
    ep = mgmt.Endpoint(br.write, br.read_available, window=args.host_window, rto_ms=args.rto, arq=ARQ[args.arq])
    ep.connect()
    return br, ep


def _health_line(h: mgmt.Health) -> str:
    return (f"health {h.state:8s} | frames ok {h.frames_ok} bad {h.frames_bad} "
            f"({h.frame_err_ppm / 10000:.2f} % errors) | retransmits {h.retx_ppm / 10000:.2f} % | "
            f"rtt {h.rtt_avg_ms} ms | last rx {h.ms_since_rx} ms ago | drops {h.drops}")


def _print_config(c: mgmt.Config) -> None:
    print(f"config  window {c.window}, {'selective repeat' if c.arq else 'Go-Back-N'}, {'CRC-32' if c.fcs else 'CRC-16'}, rto {c.rto_ms} ms, keepalive "
          f"{c.keepalive_ms} ms, down after {c.down_after_ms} ms, degraded above "
          f"{c.degraded_frame_err_ppm / 10000:g} % frame errors or {c.degraded_retx_ppm / 10000:g} % retransmits")


def cmd_version(args) -> int:
    br, ep = _mgmt(args)
    try:
        v = ep.version()
        print(f"board API {v['major']}.{v['minor']}.{v['patch']}, firmware id 0x{v.get('fw_id', 0):08x}, "
              f"max message {v['max_message']} bytes; host tool {VERSION}")
    finally:
        br.close()
    return 0


def cmd_status(args) -> int:
    br, ep = _mgmt(args)
    try:
        v = ep.version()
        print(f"board   API {v['major']}.{v['minor']}.{v['patch']} on {args.port}")
        _print_config(ep.get_config())
        print(_health_line(ep.health()))
        s = ep.stats()
        print(f"counters msgs in {s['msg_received']} out {s['msg_sent']} dropped {s['msg_dropped']} | "
              f"frames rx {s['rx_frames']} crc {s['rx_crc_err']} bad {s['rx_bad_frame']} | "
              f"retx {s['tx_retx']} timeouts {s['timeouts']} | keepalives rx {s['rx_ctrl']} | "
              f"health changes {s['health_changes']}")
    finally:
        br.close()
    return 0


def cmd_board_stats(args) -> int:
    br, ep = _mgmt(args)
    try:
        for k, v in ep.stats().items():
            print(f"{k:16s} {v}")
        if args.reset:
            ep.reset_stats()
            print("counters reset")
    finally:
        br.close()
    return 0


def cmd_health(args) -> int:
    br, ep = _mgmt(args)
    try:
        end = time.monotonic() + args.watch
        n = 0
        while True:
            try:
                print(_health_line(ep.health()), flush=True)
            except TimeoutError:
                print("health  no reply from the board in 2 s (wire out? the board's view is on its [link] line)", flush=True)
            if time.monotonic() >= end:
                break
            t_next = time.monotonic() + 1.0
            while time.monotonic() < t_next:      # keep the link busy (or just alive) until the next sample
                if args.load and ep.link.window_free() > 0 and ep.link.outstanding() < 4:
                    ep.send(bytes([mgmt.CHAN_DATA]) + n.to_bytes(4, "little") + bytes(59))
                    n += 1
                if not ep.pump():
                    time.sleep(0.001)
                ep.rx.clear()
                ep.data.clear()
    finally:
        br.close()
    return 0


def cmd_config(args) -> int:
    br, ep = _mgmt(args)
    try:
        c = ep.get_config()
        changes = {"window": args.window, "rto_ms": args.board_rto, "keepalive_ms": args.keepalive,
                   "down_after_ms": args.down_after}
        changes = {k: v for k, v in changes.items() if v is not None}
        for k, v in changes.items():
            setattr(c, k, v)
        try:
            if changes:
                c = ep.set_config(c)
        except mgmt.MgmtError as e:
            print(f"error: {e}")
            return 2
        _print_config(c)
    finally:
        br.close()
    return 0


def cmd_hil(args) -> int:
    br = _open(args)
    br.zero()
    br.read_available()
    lines = [hil.header()]
    print(hil.header(), flush=True)
    try:
        runner = hil.Runner(br, lambda: mgmt.Endpoint(br.write, br.read_available, window=args.host_window,
                                                     rto_ms=args.rto, arq=ARQ[args.arq]),
                            seed=args.seed, log=lambda r: (print(r, flush=True), lines.append(r)))
        cases = [hil.Case(c.name, c.flip_ppm, c.drop_ppm,
                          args.board_window if c.board_window == 8 else c.board_window,
                          args.seconds, c.expect_health, c.reconfig, c.reconnect) for c in hil.DEFAULT_CASES]
        res = runner.run(cases)
    finally:
        br.close()
    summ = hil.summary(res)
    print(summ)
    if args.out:
        stamp = time.strftime("%Y-%m-%d %H:%M:%S")
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(f"# HIL run {stamp}\n\nport {args.port}, {args.arq.upper()}, laptop window {args.host_window}, "
                    f"board window {args.board_window}, "
                    f"{args.seconds:g} s per case, seed {args.seed}, "
                    f"host tool {VERSION}\n\n" + "\n".join(lines) + f"\n\n**{summ}**\n")
        with open(args.out.rsplit(".", 1)[0] + ".json", "w", encoding="utf-8") as f:
            f.write(hil.to_json(res))
        print(f"report written to {args.out} (+ .json)")
    return 0 if all(r.passed for r in res) else 1


def cmd_update(args) -> int:
    with open(args.image, "rb") as f:
        blob = f.read()
    br = _open(args)
    br.zero()
    br.read_available()
    t0 = time.monotonic()
    try:
        if args.flip_ppm:
            br.set_faults(args.flip_ppm, 0, args.seed)
            print(f"bridge injects {args.flip_ppm} ppm bit flips during the update")
        res = update.run(br, blob, lambda: mgmt.Endpoint(br.write, br.read_available, window=args.host_window,
                                                         rto_ms=args.rto, arq=ARQ[args.arq]))
    except update.UpdateError as e:
        print(f"UPDATE FAIL: {e}")
        return 1
    finally:
        try:
            br.set_faults(0, 0, 1)
        finally:
            br.close()
    ok = res["new_fw_id"] is not None
    print(f"UPDATE {'PASS' if ok else 'FAIL'}: firmware id 0x{(res['old_fw_id'] or 0):08x} -> "
          f"0x{(res['new_fw_id'] or 0):08x}, {res['bytes']} bytes, {res['retries']} retries, "
          f"{time.monotonic() - t0:.1f} s end to end")
    return 0 if ok else 1


def cmd_dashboard(args) -> int:
    br = _open(args)
    br.zero()
    br.read_available()
    mon = dashboard.Monitor(br, lambda: mgmt.Endpoint(br.write, br.read_available, window=args.host_window,
                                                      rto_ms=args.rto, arq=ARQ[args.arq]))
    mon.start()
    srv = dashboard.serve(mon, port=args.http_port)
    url = f"http://localhost:{args.http_port}"
    print(f"dashboard on {url}  (Ctrl+C to stop)", flush=True)
    if not args.no_browser:
        import webbrowser
        webbrowser.open(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        mon.stop()
        mon.join(timeout=3)
        srv.server_close()
        br.close()
    return 0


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

    lk = sub.add_parser("link", help="link protocol test against the FPGA echo app (press 'l' on the board first)")
    common(lk)
    lk.set_defaults(fn=cmd_link)
    lk.add_argument("--window", type=int, default=8)
    lk.add_argument("--sweep", action="store_true", help="windows 1..8")
    lk.add_argument("--msgs", type=int, default=2000)
    lk.add_argument("--size", type=int, default=64)
    lk.add_argument("--rto", type=int, default=150, help="laptop retransmit timeout, ms")
    lk.add_argument("--faults", nargs="+", default=["0/0"], help="flip_ppm/drop_ppm per byte, e.g. 0/0 1000/0 0/1000")
    lk.add_argument("--seed", type=int, default=7)
    lk.add_argument("--out", help="write the markdown table here")
    lk.add_argument("--arq", choices=["gbn", "sr"], default="gbn", help="session mode")
    lk.add_argument("--no-batch", action="store_true", help="one serial write per frame (the old behaviour)")

    def board(name, fn, helptext):
        p = sub.add_parser(name, help=helptext)
        common(p)
        p.add_argument("--rto", type=int, default=150, help="laptop retransmit timeout, ms (start value in SR mode)")
        p.add_argument("--arq", choices=["gbn", "sr"], default="sr", help="session mode: Go-Back-N or selective repeat")
        p.add_argument("--host-window", dest="host_window", type=int, default=8, help="laptop send window, 1..16")
        p.set_defaults(fn=fn)
        return p

    board("version", cmd_version, "board API version")
    board("status", cmd_status, "version, configuration, health and counters in one view")
    p = board("stats", cmd_board_stats, "all counters"); p.add_argument("--reset", action="store_true")
    p = board("health", cmd_health, "link health (UP / DEGRADED / DOWN)")
    p.add_argument("--watch", type=int, default=0, help="keep sampling once a second for N seconds")
    p.add_argument("--load", action="store_true", help="send data-channel traffic while watching")
    p = board("config", cmd_config, "show or change the board's link configuration")
    p.add_argument("--window", type=int)
    p.add_argument("--keepalive", type=int, help="ms (0 = off)")
    p.add_argument("--down-after", dest="down_after", type=int, help="ms")
    p.add_argument("--rto-ms", dest="board_rto", type=int, help="board retransmit timeout, ms")
    p = board("hil", cmd_hil, "hardware-in-the-loop suite: fault cases with pass/fail (board in link mode)")
    p.add_argument("--seconds", type=float, default=5.0, help="traffic time per case")
    p.add_argument("--seed", type=int, default=11, help="fault-injection seed (reproducible runs)")
    p.add_argument("--board-window", type=int, default=8, help="board send window for the standard cases, 1..16")
    p.add_argument("--out", help="write the markdown report here (and a .json next to it)")
    p = board("update", cmd_update, "firmware update over the link (board in link mode)")
    p.add_argument("--image", required=True, help="neorv32_exe.bin to install")
    p.add_argument("--flip-ppm", type=int, default=0, help="inject bit flips during the update (robustness demo)")
    p.add_argument("--seed", type=int, default=5)
    p = board("dashboard", cmd_dashboard, "live health dashboard in the browser (board in link mode)")
    p.add_argument("--http-port", type=int, default=8765)
    p.add_argument("--no-browser", action="store_true")
    bn = sub.add_parser("bench", help="CPU cost of the Python link endpoint (no hardware)")
    bn.set_defaults(fn=cmd_bench)
    bn.add_argument("--msgs", type=int, default=3000)
    bn.add_argument("--size", type=int, default=64)

    args = ap.parse_args(argv)
    if args.group is None:
        ap.print_help()
        return 0
    try:
        return args.fn(args)
    except TimeoutError as e:                       # board not answering: one clear line, no traceback
        print(f"error: {e}")
        return 3


if __name__ == "__main__":
    sys.exit(main())

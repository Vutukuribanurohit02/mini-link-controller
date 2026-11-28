"""End-to-end link test against the FPGA echo app (firmware link mode, console key 'l').

Laptop (Python Go-Back-N, mlc_host.link) -> STM32 bridge -> FPGA (C Go-Back-N, fw/src/link)
-> echo -> back. Every echoed payload is checked against what was sent, in order.
"""
from __future__ import annotations

import random
import time
from dataclasses import dataclass

from . import frame as fr
from .bridge import BOTH, Bridge
from .link import Link

LINE_BYTES_PER_S = 625000 / 10          # 8N1 at 625 kbaud
APP_INFLIGHT = 16                       # FPGA echo ring is 32: never overrun it


def payload(i: int, n: int) -> bytes:
    rng = random.Random(i)
    return i.to_bytes(4, "little") + bytes(rng.randrange(256) for _ in range(n - 4))


@dataclass
class RunResult:
    window: int
    msgs: int
    payload_bytes: int
    seconds: float
    errors: int
    retx: int
    crc_err: int
    timeouts: int
    nacks_rx: int
    rtt_avg_ms: float
    flips: int
    drops: int

    @property
    def goodput(self) -> float:
        return self.payload_bytes / self.seconds if self.seconds > 0 else 0.0

    @property
    def line_pct(self) -> float:
        return 100.0 * self.goodput / LINE_BYTES_PER_S


class LinkSession:
    """One link session; the FPGA must have been put in link mode ('l') just before."""

    def __init__(self, br: Bridge, rto_ms: int = 150) -> None:
        self.br = br
        self.t0 = time.monotonic()
        self.rx: list[bytes] = []
        self.link = Link(br.write, self.rx.append, window=1, fcs=fr.CRC16, rto_ms=rto_ms)
        self.next_msg = 0                # message index continues across runs (seq continues too)

    def now(self) -> int:
        return int((time.monotonic() - self.t0) * 1000) & 0xFFFFFFFF

    def run(self, window: int, n_msgs: int, size: int = 64, stall_s: float = 5.0) -> RunResult:
        L = self.link
        L.window = window
        s0 = {k: getattr(L.stats, k) for k in ("tx_retx", "rx_crc_err", "timeouts", "rx_nack")}
        rtt0 = len(L.stats.rtt_samples)
        b0 = self.br.stats()
        first = self.next_msg
        sent = got = errors = 0
        self.rx.clear()
        t_start = last = time.monotonic()
        while got < n_msgs:
            now = self.now()
            while sent < n_msgs and sent - got < APP_INFLIGHT and L.window_free() > 0:
                L.send(payload(first + sent, size), now)
                sent += 1
            data = self.br.read_available()
            if data:
                L.rx_bytes(data, self.now())
            L.poll(self.now())
            while self.rx:
                p = self.rx.pop(0)
                if p != payload(first + got, size):
                    errors += 1
                got += 1
                last = time.monotonic()
            if time.monotonic() - last > stall_s:
                raise TimeoutError(f"no echo for {stall_s} s at {got}/{n_msgs} (is the FPGA in link mode? press 'l')")
            if not data:
                time.sleep(0.0005)
        dt = time.monotonic() - t_start
        self.next_msg += n_msgs
        b1 = self.br.stats()
        rtts = L.stats.rtt_samples[rtt0:]
        return RunResult(window, n_msgs, n_msgs * size, dt, errors,
                         L.stats.tx_retx - s0["tx_retx"], L.stats.rx_crc_err - s0["rx_crc_err"],
                         L.stats.timeouts - s0["timeouts"], L.stats.rx_nack - s0["rx_nack"],
                         sum(rtts) / len(rtts) if rtts else 0.0,
                         (b1.to_fpga.flips + b1.to_pc.flips) - (b0.to_fpga.flips + b0.to_pc.flips),
                         (b1.to_fpga.drops + b1.to_pc.drops) - (b0.to_fpga.drops + b0.to_pc.drops))


def header() -> str:
    return ("| window | faults (flip/drop ppm) | messages | payload | time | goodput | % of line | "
            "errors | retx | CRC fails | timeouts | NACKs | RTT avg | injected flips/drops |\n"
            "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")


def row(r: RunResult, flip: int, drop: int) -> str:
    return (f"| {r.window} | {flip}/{drop} | {r.msgs} | {r.payload_bytes} B | {r.seconds:.2f} s | "
            f"{r.goodput / 1000:.1f} kB/s | {r.line_pct:.1f} % | {r.errors} | {r.retx} | {r.crc_err} | "
            f"{r.timeouts} | {r.nacks_rx} | {r.rtt_avg_ms:.1f} ms | {r.flips}/{r.drops} |")


def set_faults(br: Bridge, flip: int, drop: int, seed: int) -> None:
    br.set_faults(flip, drop, seed, BOTH)

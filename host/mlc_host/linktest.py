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
    """Data-channel message: byte 0 = channel 0 (echoed by the board), then the index and noise."""
    rng = random.Random(i)
    return bytes([0]) + i.to_bytes(4, "little") + bytes(rng.randrange(256) for _ in range(n - 5))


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
    cpu_pct: float = 0.0            # process CPU time / wall time (all Python threads)
    writes: int = 0                 # serial write() calls during the run

    @property
    def goodput(self) -> float:
        return self.payload_bytes / self.seconds if self.seconds > 0 else 0.0

    @property
    def line_pct(self) -> float:
        return 100.0 * self.goodput / LINE_BYTES_PER_S


class LinkSession:
    """One link session; the FPGA must have been put in link mode ('l') just before."""

    def __init__(self, br: Bridge, rto_ms: int = 150, arq: int = 0) -> None:
        self.br = br
        self.t0 = time.monotonic()
        self.rx: list[bytes] = []
        # Frames are collected and written once per loop pass. One serial write per frame costs
        # about one 1 ms USB frame each on the ST-LINK VCP, which capped goodput at ~500 msg/s.
        self.txbuf = bytearray()
        self.batch_writes = True
        self.link = Link(self._tx, self.rx.append, window=1, fcs=fr.CRC16, rto_ms=rto_ms, arq=arq)
        self.next_msg = 0                # message index continues across runs (seq continues too)
        self.connected = False

    def connect(self, timeout_s: float = 3.0) -> None:
        """Fresh session (CTRL RESET): both ends restart their sequence numbers at 0."""
        deadline = time.monotonic() + timeout_s
        next_try = 0.0
        while not self.link.reset_acked:
            if time.monotonic() >= next_try:
                self.link.send_reset()
                self._flush()
                next_try = time.monotonic() + 0.25
            if time.monotonic() > deadline:
                raise TimeoutError("no answer from the board (is it in link mode? press 'L' in Tera Term)")
            data = self.br.read_available()
            if data:
                self.link.rx_bytes(data, self.now())
            else:
                time.sleep(0.001)
        self.rx.clear()
        self.connected = True

    def _tx(self, wire: bytes) -> None:
        if self.batch_writes:
            self.txbuf += wire
        else:
            self.br.write(wire)
            self.writes += 1

    def _flush(self) -> None:
        if self.txbuf:
            self.br.write(bytes(self.txbuf))
            self.txbuf.clear()
            self.writes += 1

    writes = 0

    def now(self) -> int:
        return int((time.monotonic() - self.t0) * 1000) & 0xFFFFFFFF

    def run(self, window: int, n_msgs: int, size: int = 64, stall_s: float = 5.0) -> RunResult:
        if not self.connected:
            self.connect()
        L = self.link
        L.window = window
        s0 = {k: getattr(L.stats, k) for k in ("tx_retx", "rx_crc_err", "timeouts", "rx_nack")}
        rtt0 = len(L.stats.rtt_samples)
        b0 = self.br.stats()
        w0 = self.writes
        first = self.next_msg
        sent = got = errors = 0
        self.rx.clear()
        t_start = last = time.monotonic()
        cpu0 = time.process_time()
        while got < n_msgs:
            now = self.now()
            while sent < n_msgs and sent - got < APP_INFLIGHT and L.window_free() > 0:
                L.send(payload(first + sent, size), now)
                sent += 1
            self._flush()
            data = self.br.read_available()
            if data:
                L.rx_bytes(data, self.now())
            L.poll(self.now())
            self._flush()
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
        cpu = time.process_time() - cpu0
        self.next_msg += n_msgs
        b1 = self.br.stats()
        rtts = L.stats.rtt_samples[rtt0:]
        return RunResult(window, n_msgs, n_msgs * size, dt, errors,
                         L.stats.tx_retx - s0["tx_retx"], L.stats.rx_crc_err - s0["rx_crc_err"],
                         L.stats.timeouts - s0["timeouts"], L.stats.rx_nack - s0["rx_nack"],
                         sum(rtts) / len(rtts) if rtts else 0.0,
                         (b1.to_fpga.flips + b1.to_pc.flips) - (b0.to_fpga.flips + b0.to_pc.flips),
                         (b1.to_fpga.drops + b1.to_pc.drops) - (b0.to_fpga.drops + b0.to_pc.drops),
                         100.0 * cpu / dt if dt > 0 else 0.0, self.writes - w0)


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


def bench(n_msgs: int = 2000, size: int = 64, window: int = 8) -> dict:
    """CPU cost of the Python endpoint, no hardware: two Links wired back to back in memory.

    The laptop end in a real run encodes one DATA + one ACK and decodes one DATA + one ACK per
    message, which is exactly one end's share here, so per-message cost = total / 2.
    """
    a_rx: list = []
    b_rx: list = []
    a_out = bytearray()
    b_out = bytearray()
    a = Link(a_out.extend, a_rx.append, window=window, rto_ms=10**6)
    b = Link(b_out.extend, b_rx.append, window=window, rto_ms=10**6)
    msgs = [payload(i, size) for i in range(n_msgs)]
    sent = 0
    t0, c0 = time.perf_counter(), time.process_time()
    while len(a_rx) < n_msgs:
        while sent < n_msgs and sent - len(a_rx) < APP_INFLIGHT and a.window_free() > 0:
            a.send(msgs[sent], 0)
            sent += 1
        if a_out:
            d = bytes(a_out); a_out.clear(); b.rx_bytes(d, 0)
        while b_rx and b.window_free() > 0:
            b.send(b_rx.pop(0), 0)
        if b_out:
            d = bytes(b_out); b_out.clear(); a.rx_bytes(d, 0)
    wall, cpu = time.perf_counter() - t0, time.process_time() - c0
    assert a_rx == msgs
    per_msg_us = cpu / n_msgs / 2 * 1e6
    return {"msgs": n_msgs, "cpu_s": cpu, "wall_s": wall, "us_per_msg_one_end": per_msg_us,
            "max_msgs_per_s": 1e6 / per_msg_us, "max_goodput_kBps": size / per_msg_us * 1e3}

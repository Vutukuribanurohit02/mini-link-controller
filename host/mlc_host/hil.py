"""Hardware-in-the-loop test: laptop -> STM32 bridge (fault injector) -> FPGA board, fully scripted.

Every case streams data-channel messages through the board's echo app for a fixed time while
the bridge injects seeded bit flips / byte drops, and checks:
  * every message comes back exactly once, in order, byte-for-byte  (no loss, no corruption)
  * the board lost nothing in its receive queue                       (msg_dropped delta = 0)
  * the board's health verdict matches the injected condition          (UP / DEGRADED)
It also covers live reconfiguration, recovery after faults and a fresh session mid-test.
The same code runs against the real board (`mlc hil --port COM4`) and, in CI, against a
software twin (C device code + bridge model).
"""
from __future__ import annotations

import json
import random
import time
from dataclasses import asdict, dataclass, field
from typing import Callable, List, Optional

from . import mgmt
from .bridge import Bridge


@dataclass
class Case:
    name: str
    flip_ppm: int = 0
    drop_ppm: int = 0
    board_window: int = 8
    seconds: float = 5.0
    expect_health: Optional[str] = None       # "UP" / "DEGRADED" / None (don't care)
    reconfig: bool = False                     # change the board window 8 -> 2 -> 8 during traffic
    reconnect: bool = False                    # start a fresh session (CTRL RESET) before the case


@dataclass
class CaseResult:
    name: str
    flip_ppm: int
    drop_ppm: int
    board_window: int
    msgs: int = 0
    bytes: int = 0
    seconds: float = 0.0
    lost: int = 0
    corrupt: int = 0
    out_of_order: int = 0
    board_dropped: int = 0
    board_retx: int = 0
    board_timeouts: int = 0
    board_nack_rx: int = 0
    board_crc: int = 0
    board_busy: int = 0
    host_retx: int = 0
    injected_flips: int = 0
    injected_drops: int = 0
    health: str = ""
    health_err_pct: float = 0.0
    expect_health: Optional[str] = None
    checks: List[str] = field(default_factory=list)
    passed: bool = False

    @property
    def goodput_kBps(self) -> float:
        return self.bytes / self.seconds / 1000 if self.seconds else 0.0


DEFAULT_CASES = [
    Case("clean", expect_health="UP"),
    Case("bit flips 0.1 %", flip_ppm=1000),
    Case("bit flips 0.3 %", flip_ppm=3000, expect_health="DEGRADED"),
    Case("byte drops 0.1 %", drop_ppm=1000),
    Case("flips + drops, board window 2", flip_ppm=2000, drop_ppm=2000, board_window=2),
    Case("live window change W-2-W", flip_ppm=500, reconfig=True),
    Case("recovery after faults", expect_health="UP"),
    Case("fresh session mid-test", reconnect=True, expect_health="UP"),
]

PAYLOAD = 59                                     # + 1 channel byte + 4 index bytes = 64


def _msg(i: int) -> bytes:
    rng = random.Random(i)
    return bytes([mgmt.CHAN_DATA]) + i.to_bytes(4, "little") + bytes(rng.randrange(256) for _ in range(PAYLOAD))


class Runner:
    def __init__(self, br: Bridge, make_endpoint: Callable[[], mgmt.Endpoint], seed: int = 11,
                 log: Callable[[str], None] = print) -> None:
        self.br, self.make_endpoint, self.seed, self.log = br, make_endpoint, seed, log
        self.ep = self._new_endpoint()
        self.next_id = 0

    def _new_endpoint(self) -> mgmt.Endpoint:
        ep = self.make_endpoint()
        ep.timeout_s = 10.0               # management requests may cross a very noisy line
        ep.connect(timeout_s=5.0)
        return ep

    def _set_board_window(self, w: int) -> None:
        cfg = self.ep.get_config()
        cfg.window = w
        self.ep.set_config(cfg)

    def _stream(self, case: Case, r: CaseResult) -> None:
        ep = self.ep
        sent: List[int] = []
        got: List[bytes] = []
        t0 = last = time.monotonic()
        stage = 0
        while True:
            now = time.monotonic() - t0
            sending = now < case.seconds
            if case.reconfig and stage < 2 and now > case.seconds * (stage + 1) / 3:
                self._set_board_window(2 if stage == 0 else case.board_window)   # live, under traffic
                stage += 1
            while sending and ep.link.window_free() > 0:
                ep.link.send(_msg(self.next_id), ep.now())
                sent.append(self.next_id)
                self.next_id += 1
            if not ep.pump():
                time.sleep(0.0005)
            for q in (ep.rx, ep.data):
                while q:
                    m = q.pop(0)
                    if m and m[0] == mgmt.CHAN_DATA:
                        got.append(m)
                        last = time.monotonic()
            if not sending and len(got) >= len(sent):
                break
            if not sending and time.monotonic() - last > 3.0:
                break                                         # nothing more is coming: checks fail
        r.seconds = time.monotonic() - t0
        r.msgs = len(sent)
        r.bytes = len(sent) * PAYLOAD
        expected = iter(sent)
        seen = set()
        for m in got:
            idx = int.from_bytes(m[1:5], "little")
            if m != _msg(idx):
                r.corrupt += 1
            elif idx in seen or idx != next(expected, None):
                r.out_of_order += 1
            seen.add(idx)
        r.lost = len(set(sent) - seen)

    def run_case(self, case: Case) -> CaseResult:
        r = CaseResult(case.name, case.flip_ppm, case.drop_ppm, case.board_window, expect_health=case.expect_health)
        if case.reconnect:
            self.ep = self._new_endpoint()
        self.br.set_faults(0, 0, self.seed)
        self._set_board_window(case.board_window)
        s0 = self.ep.stats()
        retx0 = self.ep.link.stats.tx_retx
        b0 = self.br.stats()
        self.br.set_faults(case.flip_ppm, case.drop_ppm, self.seed)
        self._stream(case, r)
        h = self.ep.health()                              # the last 1 s period was under load
        b1 = self.br.stats()
        self.br.set_faults(0, 0, self.seed)
        s1 = self.ep.stats()
        r.health, r.health_err_pct = h.state, h.frame_err_ppm / 10000
        r.board_dropped = s1["msg_dropped"] - s0["msg_dropped"]
        r.board_retx = s1["tx_retx"] - s0["tx_retx"]
        r.board_timeouts = s1["timeouts"] - s0["timeouts"]
        r.board_nack_rx = s1["rx_nack"] - s0["rx_nack"]
        r.board_crc = s1["rx_crc_err"] - s0["rx_crc_err"]
        r.board_busy = s1["rx_busy"] - s0["rx_busy"]
        r.host_retx = self.ep.link.stats.tx_retx - retx0
        r.injected_flips = (b1.to_fpga.flips + b1.to_pc.flips) - (b0.to_fpga.flips + b0.to_pc.flips)
        r.injected_drops = (b1.to_fpga.drops + b1.to_pc.drops) - (b0.to_fpga.drops + b0.to_pc.drops)

        def check(ok: bool, what: str) -> None:
            if not ok:
                r.checks.append(what)
        check(r.msgs > 0, "no traffic")
        check(r.lost == 0, f"{r.lost} lost")
        check(r.corrupt == 0, f"{r.corrupt} corrupt")
        check(r.out_of_order == 0, f"{r.out_of_order} out of order")
        check(r.board_dropped == 0, f"board dropped {r.board_dropped}")
        if case.flip_ppm or case.drop_ppm:
            check(r.injected_flips + r.injected_drops > 0, "no faults were injected")
        if case.expect_health:
            check(r.health == case.expect_health, f"health {r.health}, expected {case.expect_health}")
        r.passed = not r.checks
        self.log(row(r))
        return r

    def run(self, cases: List[Case]) -> List[CaseResult]:
        try:
            return [self.run_case(c) for c in cases]
        finally:
            self.br.set_faults(0, 0, self.seed)
            try:
                self._set_board_window(8)
            except Exception:                              # best effort: leave the board as found
                pass


def header() -> str:
    return ("| case | flips/drops ppm | board window | messages | goodput | lost | corrupt | order | "
            "board drops | injected flips/drops | board retx | host retx | board CRC | rx busy | health | result |\n"
            "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")


def row(r: CaseResult) -> str:
    verdict = "PASS" if r.passed else "FAIL: " + ", ".join(r.checks)
    exp = f" (exp. {r.expect_health})" if r.expect_health else ""
    return (f"| {r.name} | {r.flip_ppm}/{r.drop_ppm} | {r.board_window} | {r.msgs} | {r.goodput_kBps:.1f} kB/s | "
            f"{r.lost} | {r.corrupt} | {r.out_of_order} | {r.board_dropped} | {r.injected_flips}/{r.injected_drops} | "
            f"{r.board_retx} | {r.host_retx} | {r.board_crc} | {r.board_busy} | {r.health} {r.health_err_pct:.2f} %{exp} | {verdict} |")


def summary(results: List[CaseResult]) -> str:
    n = sum(r.msgs for r in results)
    inj = sum(r.injected_flips + r.injected_drops for r in results)
    bad = sum(r.lost + r.corrupt + r.out_of_order + r.board_dropped for r in results)
    ok = sum(r.passed for r in results)
    return (f"HIL {'PASS' if ok == len(results) else 'FAIL'}: {ok}/{len(results)} cases, {n} messages, "
            f"{inj} injected faults, {bad} lost/corrupt/reordered/dropped")


def to_json(results: List[CaseResult]) -> str:
    return json.dumps([dict(asdict(r), goodput_kBps=round(r.goodput_kBps, 2)) for r in results], indent=2)

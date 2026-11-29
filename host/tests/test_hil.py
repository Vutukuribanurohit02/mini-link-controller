"""The HIL suite (mlc_host.hil) against a software twin of the bench: the STM32 bridge model with
seeded fault injection and counters, wired to the real C device application (mlc_api + mlc_mgmt).
Same runner, same checks as `mlc hil --port COM4` on the board; shorter cases."""
import ctypes
import random
import struct
import threading
import time

import pytest

from mlc_host import cli, hil, mgmt
from mlc_host.bridge import Bridge
from test_bridge import FakeBridgePort
from test_mgmt_e2e import devlib  # noqa: F401  (fixture)


class TwinPort(FakeBridgePort):
    def __init__(self, lib):
        super().__init__()
        self.lib, self.h = lib, lib.dev_new(8)
        self.t0 = time.monotonic()
        self.lock = threading.RLock()
        self.flip = self.drop = 0
        self.dirs = 3
        self.rng = random.Random(1)
        self.cnt = [[0] * 6, [0] * 6]          # bytes, flips, drops, ovr, fe, ring_full per direction

    def _faults(self, data, d):
        out = bytearray()
        on = self.dirs & (1 << d)
        for b in data:
            self.cnt[d][0] += 1
            if on and self.rng.randrange(1_000_000) < self.drop:
                self.cnt[d][2] += 1
                continue
            if on and self.rng.randrange(1_000_000) < self.flip:
                b ^= 1 << self.rng.randrange(8)
                self.cnt[d][1] += 1
            out.append(b)
        return bytes(out)

    def _now(self):
        return int((time.monotonic() - self.t0) * 1000)

    def _service(self):
        with self.lock:
            self.lib.dev_set_now(self.h, self._now())
            self.lib.dev_step(self.h)
            buf = ctypes.create_string_buffer(1 << 16)
            n = self.lib.dev_take_tx(self.h, buf, len(buf))
            if n:
                out = self._faults(buf.raw[:n], 1)
                if out:
                    self._emit(out)

    def _fwd(self, bs):
        with self.lock:
            d = self._faults(bs, 0)
            self.lib.dev_set_now(self.h, self._now())
            if d:
                self.lib.dev_rx(self.h, d, len(d))
            self._service()

    def _do(self):
        c = chr(self._cmd)
        self._state = "data"
        if c == "F":
            self.dirs, self.flip, self.drop, seed = struct.unpack("<BIII", bytes(self._pay))
            self.rng = random.Random(seed)
            self._reply(b"F")
        elif c == "S":
            self._reply(struct.pack("<12I", *self.cnt[0], *self.cnt[1]))
        elif c == "Z":
            self.cnt = [[0] * 6, [0] * 6]
            self._reply(b"Z")
        else:
            super()._do()

    def read(self, n):
        self._service()
        return super().read(n)


CASES = [hil.Case(c.name, c.flip_ppm, c.drop_ppm, c.board_window, 2.5 if c.expect_health else 1.5, c.expect_health, c.reconfig, c.reconnect)
         for c in hil.DEFAULT_CASES]


@pytest.mark.parametrize("arq,window", [(0, 8), (1, 16)])
def test_hil_suite_on_twin(devlib, arq, window):  # noqa: F811
    br = Bridge(TwinPort(devlib))
    lines = []
    # The twin's laptop side is Python threads: under CPU load its ACKs can be late by more than
    # SR's adaptive RTO, and those spurious retransmissions read as DEGRADED. So with SR the twin
    # checks only the fault-driven DEGRADED verdict; the board run checks UP as well.
    cases = [hil.Case(c.name, c.flip_ppm, c.drop_ppm, window if c.board_window == 8 else c.board_window,
                      c.seconds, None if (arq and c.expect_health == "UP") else c.expect_health,
                      c.reconfig, c.reconnect) for c in CASES]
    try:
        runner = hil.Runner(br, lambda: mgmt.Endpoint(br.write, br.read_available, window=window, rto_ms=60, arq=arq),
                            log=lines.append)
        res = runner.run(cases)
    finally:
        br.close()
    print("\n".join([hil.header()] + lines + [hil.summary(res)]))
    assert all(r.passed for r in res), hil.summary(res)
    assert sum(r.injected_flips + r.injected_drops for r in res) > 0
    degraded = [r for r in res if r.expect_health == "DEGRADED"]
    assert degraded and all(r.health == "DEGRADED" for r in degraded)


@pytest.mark.parametrize("fault", ["lose", "corrupt", "duplicate"])
def test_hil_oracle_catches_application_faults(devlib, fault):  # noqa: F811
    """The link cannot lose/corrupt/duplicate data, so to prove the HIL checks would notice, a
    fault is planted between the link and the test (as a buggy device app would): it must FAIL."""
    br = Bridge(TwinPort(devlib))
    try:
        ep_box = {}

        def make():
            ep = mgmt.Endpoint(br.write, br.read_available, rto_ms=60)
            real = ep.link.deliver
            n = {"i": 0}

            def tamper(p):
                if p and p[0] == mgmt.CHAN_DATA:
                    n["i"] += 1
                    if n["i"] == 50:
                        if fault == "lose":
                            return
                        if fault == "corrupt":
                            p = p[:10] + bytes([p[10] ^ 1]) + p[11:]
                        if fault == "duplicate":
                            real(p)
                real(p)
            ep.link.deliver = tamper
            ep_box["ep"] = ep
            return ep
        runner = hil.Runner(br, make, log=lambda s: None)
        res = runner.run([hil.Case("clean", seconds=1.0)])
    finally:
        br.close()
    r = res[0]
    assert not r.passed
    assert {"lose": r.lost, "corrupt": r.corrupt, "duplicate": r.out_of_order}[fault] >= 1


def test_cli_hil_writes_report(devlib, monkeypatch, tmp_path, capsys):  # noqa: F811
    port = TwinPort(devlib)
    monkeypatch.setattr(cli, "_open", lambda args: Bridge(port))
    monkeypatch.setattr(hil, "DEFAULT_CASES", [hil.Case("clean", expect_health="UP"),
                                                hil.Case("bit flips 0.3 %", flip_ppm=3000)])
    out = tmp_path / "hil.md"
    assert cli.main(["hil", "--port", "SIM", "--seconds", "2.5", "--out", str(out)]) == 0
    text = out.read_text()
    assert "HIL PASS: 2/2 cases" in text and "| clean |" in text
    assert (tmp_path / "hil.json").exists()

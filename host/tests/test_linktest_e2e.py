"""`mlc link` end to end against a model: bridge (Python model) + FPGA = the real C link engine
running the same echo app as fw/app/boot (link mode), with fault injection on the wire."""
import random
import threading
import time

import pytest

from mlc_host import frame as fr
from mlc_host import linktest
from mlc_host.bridge import Bridge
from mlc_host.status import Status
from test_bridge import FakeBridgePort
from test_link_interop import CEnd, clib  # noqa: F401  (fixture)


class FpgaEchoPort(FakeBridgePort):
    def __init__(self, lib, flip=0.0, drop=0.0, seed=1):
        super().__init__()
        self.fpga = CEnd(lib, 8, fr.CRC16, 100)
        self.ring = []
        self.rng = random.Random(seed)
        self.flip, self.drop = flip, drop
        self.t0 = time.monotonic()
        self.lock = threading.RLock()     # the bridge reader thread and the test thread both drive the model

    def _now(self):
        return int((time.monotonic() - self.t0) * 1000)

    def _wire(self, data):
        out = bytearray()
        for b in data:
            if self.rng.random() < self.drop:
                continue
            if self.rng.random() < self.flip:
                b ^= 1 << self.rng.randrange(8)
            out.append(b)
        return bytes(out)

    def _fwd(self, bs):                      # laptop -> FPGA
        with self.lock:
            self.forwarded += len(bs)
            self.fpga.rx_bytes(self._wire(bs), self._now())
            self._service()

    def _service(self):
        with self.lock:
            self._service_locked()

    def _service_locked(self):
        now = self._now()
        self.ring += self.fpga.take_msgs()
        while self.ring and self.fpga.send(self.ring[0], now) == Status.OK:
            self.ring.pop(0)
        self.fpga.poll(now)
        out = self.fpga.take_tx()
        if out:
            self._emit(self._wire(out))      # FPGA -> laptop

    def read(self, n):
        self._service()
        return super().read(n)


@pytest.mark.parametrize("flip,drop", [(0.0, 0.0), (0.002, 0.0), (0.0, 0.002)])
def test_link_session_against_c_fpga(clib, flip, drop):  # noqa: F811
    br = Bridge(FpgaEchoPort(clib, flip, drop))
    try:
        s = linktest.LinkSession(br, rto_ms=60)
        for w in (1, 8):
            r = s.run(w, 150)
            assert r.errors == 0 and r.msgs == 150
            if flip or drop:
                pass
            else:
                assert r.retx == 0
    finally:
        br.close()

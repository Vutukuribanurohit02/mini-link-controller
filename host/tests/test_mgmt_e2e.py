"""Host management client (mlc_host.mgmt) against the real C device application
(fw/src/api: mlc_api + mlc_mgmt) built as a shared library, on a simulated clock and wire."""
import ctypes
import random
import shutil
import subprocess
import tempfile
from pathlib import Path

import pytest

from mlc_host import mgmt
from mlc_host.status import Status

ROOT = Path(__file__).resolve().parents[2]
FW = ROOT / "fw"


@pytest.fixture(scope="module")
def devlib():
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no C compiler")
    out = Path(tempfile.mkdtemp()) / "libmlcdev.so"
    srcs = [str(p) for p in sorted((FW / "src" / "link").glob("*.c"))]
    srcs += [str(p) for p in sorted((FW / "src" / "api").glob("*.c"))]
    srcs.append(str(Path(__file__).with_name("c_dev_shim.c")))
    subprocess.run([cc, "-std=c11", "-O1", "-shared", "-fPIC", "-I", str(FW / "src" / "link"),
                    "-I", str(FW / "include"), *srcs, "-o", str(out)], check=True)
    lib = ctypes.CDLL(str(out))
    lib.dev_new.restype = ctypes.c_void_p
    lib.dev_new.argtypes = [ctypes.c_int]
    lib.dev_free.argtypes = [ctypes.c_void_p]
    lib.dev_set_now.argtypes = [ctypes.c_void_p, ctypes.c_uint]
    lib.dev_rx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
    lib.dev_step.argtypes = [ctypes.c_void_p]
    lib.dev_health.argtypes = [ctypes.c_void_p]
    lib.dev_window.argtypes = [ctypes.c_void_p]
    lib.dev_window.restype = ctypes.c_uint
    lib.dev_take_tx.restype = ctypes.c_size_t
    lib.dev_take_tx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
    return lib


class Board:
    """The C device on a simulated wire. The host's clock drives both ends (1 ms per idle step)."""

    def __init__(self, lib, flip=0.0, drop=0.0, seed=1):
        self.lib, self.h = lib, lib.dev_new(8)
        self.t = 0.0
        self.rng, self.flip, self.drop = random.Random(seed), flip, drop
        self.cut = False

    def clock(self):
        return self.t

    def _sync(self):
        self.lib.dev_set_now(self.h, int(self.t * 1000))

    def _wire(self, data):
        out = bytearray()
        for b in data:
            if self.cut or self.rng.random() < self.drop:
                continue
            if self.rng.random() < self.flip:
                b ^= 1 << self.rng.randrange(8)
            out.append(b)
        return bytes(out)

    def write(self, data):                      # host -> board
        self._sync()
        d = self._wire(data)
        if d:
            self.lib.dev_rx(self.h, d, len(d))

    def read(self):                             # board -> host
        self._sync()
        self.lib.dev_step(self.h)
        buf = ctypes.create_string_buffer(1 << 16)
        n = self.lib.dev_take_tx(self.h, buf, len(buf))
        return self._wire(buf.raw[:n])

    def idle(self):
        self.t += 0.001

    def advance(self, seconds):
        for _ in range(int(seconds * 1000)):
            self.idle()
            self.read()

    def endpoint(self, window=8):
        return mgmt.Endpoint(self.write, self.read, window=window, rto_ms=60, clock=self.clock, idle=self.idle)


def test_connect_version_config_stats_health(devlib):
    b = Board(devlib)
    ep = b.endpoint()
    ep.connect()
    v = ep.version()
    assert (v["major"], v["minor"], v["patch"]) == (1, 1, 0) and v["max_message"] == 64
    cfg = ep.get_config()
    assert cfg.window == 8 and cfg.rto_ms == 100 and cfg.keepalive_ms == 500
    cfg.window = 4
    assert ep.set_config(cfg).window == 4
    assert devlib.dev_window(b.h) == 4
    assert ep.get_config().window == 4
    cfg.window = 17
    with pytest.raises(mgmt.MgmtError) as e:
        ep.set_config(cfg)
    assert e.value.status == Status.E_ARG and devlib.dev_window(b.h) == 4
    for i in range(30):                          # data channel: echoed
        ep.send(bytes([mgmt.CHAN_DATA, i]) + b"x" * 20)
    s = ep.stats()
    assert len(s) == 25
    assert s["msg_received"] >= 30 + 5 and s["msg_dropped"] == 0
    h = ep.health()
    assert h.state == "UP" and h.frames_bad == 0
    ep.reset_stats()
    assert ep.stats()["rx_crc_err"] == 0


def test_idle_link_stays_up_and_new_host_resyncs(devlib):
    b = Board(devlib)
    ep = b.endpoint()
    ep.connect()
    for _ in range(5000):                         # 5 s idle: only keepalives
        ep.pump()
        b.idle()
    assert ep.health().state == "UP"
    s = ep.stats()
    assert s["rx_ctrl"] >= 8 and s["health_changes"] == 0
    ep2 = b.endpoint()                            # a second CLI run: fresh sequence numbers
    ep2.connect()
    assert ep2.version()["major"] == 1


def test_silent_host_goes_down_then_recovers(devlib):
    b = Board(devlib)
    ep = b.endpoint()
    ep.connect()
    b.advance(3.0)                               # host process gone: no keepalives
    assert devlib.dev_health(b.h) == 0           # DOWN
    ep = b.endpoint()
    ep.connect()
    h = ep.health()
    assert h.state == "UP"
    assert ep.stats()["health_changes"] == 2      # UP -> DOWN -> UP


def test_management_survives_bit_errors(devlib):
    b = Board(devlib, flip=0.002, drop=0.001, seed=5)
    ep = b.endpoint()
    ep.connect(timeout_s=5)
    for _ in range(20):
        assert ep.version()["major"] == 1
        assert len(ep.stats()) == 25
    s = ep.stats()
    assert s["rx_crc_err"] + s["rx_bad_frame"] + s["rx_abort"] > 0     # errors happened and were recovered


def test_no_message_lost_when_board_replies_are_stuck(devlib):
    """The board-run case: noisy line, board window 2, host keeps 8 in flight. The board's echo
    replies queue up behind retransmissions; its receive queue must pause the link, not drop."""
    b = Board(devlib, flip=0.003, seed=9)
    ep = b.endpoint()
    ep.connect(timeout_s=5)
    cfg = ep.get_config()
    cfg.window = 2
    ep.set_config(cfg)
    n, got = 400, []
    sent = 0
    while len(got) < n:
        while sent < n and ep.link.window_free() > 0:
            ep.link.send(bytes([mgmt.CHAN_DATA]) + sent.to_bytes(4, "little") + bytes(40), ep.now())
            sent += 1
        if not ep.pump():
            b.idle()
        while ep.rx:
            m = ep.rx.pop(0)
            if m[0] == mgmt.CHAN_DATA:
                got.append(int.from_bytes(m[1:5], "little"))
        assert b.t < 600, f"stalled at {len(got)}/{n}"
    assert got == list(range(n))
    s = ep.stats()
    assert s["msg_dropped"] == 0 and s["rx_crc_err"] > 0

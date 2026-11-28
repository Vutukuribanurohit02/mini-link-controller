"""Python Go-Back-N endpoint vs. the C engine (fw/src/link) through a lossy, delayed channel.

The C sources are compiled into a shared library with the system C compiler; the test is skipped
when no compiler is available. Every message must arrive exactly once, in order, unchanged.
"""
import ctypes
import os
import random
import shutil
import subprocess
import tempfile
from pathlib import Path

import pytest

from mlc_host import frame as fr
from mlc_host.link import Link
from mlc_host.status import Status

ROOT = Path(__file__).resolve().parents[2]
LINK_SRC = ROOT / "fw" / "src" / "link"


@pytest.fixture(scope="module")
def clib():
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no C compiler")
    out = Path(tempfile.mkdtemp()) / "libmlclink.so"
    srcs = [str(p) for p in sorted(LINK_SRC.glob("*.c"))] + [str(Path(__file__).with_name("c_link_shim.c"))]
    subprocess.run([cc, "-std=c11", "-O1", "-shared", "-fPIC", "-I", str(LINK_SRC), "-I", str(ROOT / "fw" / "include"),
                    *srcs, "-o", str(out)], check=True)
    lib = ctypes.CDLL(str(out))
    lib.shim_new.restype = ctypes.c_void_p
    lib.shim_new.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_uint]
    for name in ("shim_send",):
        getattr(lib, name).argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint]
    lib.shim_rx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint]
    lib.shim_poll.argtypes = [ctypes.c_void_p, ctypes.c_uint]
    for name in ("shim_take_tx", "shim_take_msgs"):
        getattr(lib, name).argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
        getattr(lib, name).restype = ctypes.c_size_t
    lib.shim_free.argtypes = [ctypes.c_void_p]
    lib.shim_stats.argtypes = [ctypes.c_void_p]
    lib.shim_stats.restype = ctypes.POINTER(ctypes.c_uint32 * 21)
    lib.shim_ctrl.argtypes = [ctypes.c_void_p]
    lib.shim_reset.argtypes = [ctypes.c_void_p]
    lib.shim_pause.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.shim_reset_acked.argtypes = [ctypes.c_void_p]
    return lib


STAT_NAMES = ["tx_data", "tx_retx", "tx_ack", "tx_nack", "rx_frames", "rx_delivered", "rx_dup",
              "rx_out_of_order", "rx_crc_err", "rx_bad_frame", "rx_abort", "rx_ack", "rx_nack", "timeouts",
              "rtt_min_ms", "rtt_max_ms", "rtt_sum_ms", "rtt_samples", "tx_ctrl", "rx_ctrl", "rx_busy"]


class CEnd:
    """C engine wrapped with the same interface as mlc_host.link.Link."""

    def __init__(self, lib, window, fcs, rto):
        self.lib, self.h = lib, lib.shim_new(window, fcs, rto)
        assert self.h
        self.buf = ctypes.create_string_buffer(1 << 16)

    def send(self, p, now):
        return Status(self.lib.shim_send(self.h, p, len(p), now))

    def rx_bytes(self, d, now):
        self.lib.shim_rx(self.h, d, len(d), now)

    def poll(self, now):
        self.lib.shim_poll(self.h, now)

    def ctrl(self):
        self.lib.shim_ctrl(self.h)

    def reset(self):
        self.lib.shim_reset(self.h)

    def pause(self, p):
        self.lib.shim_pause(self.h, int(p))

    def reset_acked(self):
        return bool(self.lib.shim_reset_acked(self.h))

    def take_tx(self):
        n = self.lib.shim_take_tx(self.h, self.buf, len(self.buf))   # call first: .raw copies
        return self.buf.raw[:n]

    def stats(self):
        return dict(zip(STAT_NAMES, list(self.lib.shim_stats(self.h).contents)))

    def take_msgs(self):
        n = self.lib.shim_take_msgs(self.h, self.buf, len(self.buf))
        raw = self.buf.raw[:n]
        out, i = [], 0
        while i < len(raw):
            n = raw[i]
            out.append(raw[i + 1: i + 1 + n])
            i += 1 + n
        return out


class PyEnd:
    def __init__(self, window, fcs, rto):
        self.out, self.msgs = bytearray(), []
        self.l = Link(self.out.extend, self.msgs.append, window, fcs, rto)

    def send(self, p, now):
        return self.l.send(p, now)

    def rx_bytes(self, d, now):
        self.l.rx_bytes(d, now)

    def poll(self, now):
        self.l.poll(now)

    def ctrl(self):
        self.l.send_ctrl()

    def reset(self):
        self.l.send_reset()

    def pause(self, p):
        self.l.rx_paused = bool(p)

    def reset_acked(self):
        return self.l.reset_acked

    def take_tx(self):
        d = bytes(self.out)
        self.out.clear()
        return d

    def stats(self):
        st = self.l.stats
        d = {k: getattr(st, k) for k in STAT_NAMES[:14]}
        r = st.rtt_samples
        d.update(rtt_min_ms=min(r) if r else 0, rtt_max_ms=max(r) if r else 0, rtt_sum_ms=sum(r), rtt_samples=len(r),
                 tx_ctrl=st.tx_ctrl, rx_ctrl=st.rx_ctrl, rx_busy=st.rx_busy)
        return d

    def take_msgs(self):
        m, self.msgs[:] = list(self.msgs), []
        return m


class Wire:
    """One direction: serialisation at ~62.5 bytes/ms, fixed latency, seeded flips and drops."""

    def __init__(self, rng, flip, drop, latency=2):
        self.rng, self.flip, self.drop, self.lat = rng, flip, drop, latency
        self.q = []          # (deliver_at_ms, byte)
        self.busy = 0.0

    def put(self, data, now):
        self.busy = max(self.busy, now)
        for b in data:
            self.busy += 0.016
            if self.rng.random() < self.drop:
                continue
            if self.rng.random() < self.flip:
                b ^= 1 << self.rng.randrange(8)
            self.q.append((self.busy + self.lat, b))

    def take(self, now):
        i = 0
        while i < len(self.q) and self.q[i][0] <= now:
            i += 1
        out = bytes(b for _, b in self.q[:i])
        del self.q[:i]
        return out


def run(a, b, n_msgs, seed, flip=0.0, drop=0.0, max_ms=200000):
    rng = random.Random(seed)
    w_ab, w_ba = Wire(rng, flip, drop), Wire(rng, flip, drop)
    msgs = [bytes(rng.randrange(256) for _ in range(rng.randrange(1, 65))) for _ in range(n_msgs)]
    got_b, got_a, ia, ib = [], [], 0, 0
    for now in range(max_ms):
        while ia < n_msgs and a.send(msgs[ia], now) == Status.OK:
            ia += 1
        while ib < n_msgs and b.send(msgs[ib], now) == Status.OK:
            ib += 1
        w_ab.put(a.take_tx(), now)
        w_ba.put(b.take_tx(), now)
        b.rx_bytes(w_ab.take(now), now)
        a.rx_bytes(w_ba.take(now), now)
        a.poll(now)
        b.poll(now)
        got_b += b.take_msgs()
        got_a += a.take_msgs()
        if len(got_a) == n_msgs and len(got_b) == n_msgs:
            break
    return msgs, got_a, got_b


@pytest.mark.parametrize("window", [1, 4, 8])
@pytest.mark.parametrize("fcs", [fr.CRC16, fr.CRC32])
def test_python_vs_c_clean(clib, window, fcs):
    msgs, got_a, got_b = run(PyEnd(window, fcs, 50), CEnd(clib, window, fcs, 50), 300, seed=window)
    assert got_a == msgs and got_b == msgs


@pytest.mark.parametrize("seed", range(6))
def test_python_vs_c_lossy(clib, seed):
    msgs, got_a, got_b = run(PyEnd(8, fr.CRC16, 40), CEnd(clib, 8, fr.CRC16, 40), 300, seed, flip=0.003, drop=0.003)
    assert got_a == msgs and got_b == msgs


def test_c_vs_python_side_swapped_lossy(clib):
    msgs, got_a, got_b = run(CEnd(clib, 5, fr.CRC32, 40), PyEnd(5, fr.CRC32, 40), 300, seed=99, flip=0.005, drop=0.002)
    assert got_a == msgs and got_b == msgs


def test_wire_bytes_identical(clib):
    """Same inputs, same outputs: the two engines emit byte-identical wire traffic."""
    py, c = PyEnd(8, fr.CRC16, 30), CEnd(clib, 8, fr.CRC16, 30)
    for i in range(20):
        p = bytes([i] * (i % 64 + 1))
        assert py.send(p, i) == c.send(p, i)
    assert py.take_tx() == c.take_tx()
    for e in (py, c):
        e.poll(1000)                       # timeout -> go back N
    assert py.take_tx() == c.take_tx()


def _random_wire(rng, fcs):
    """Frames a peer might send (any type, seq, ack), sometimes corrupted, truncated or garbage."""
    kind = rng.random()
    if kind < 0.1:
        return bytes(rng.randrange(256) for _ in range(rng.randrange(1, 12)))
    t = rng.choice([fr.DATA, fr.DATA, fr.DATA, fr.ACK, fr.NACK, fr.CTRL, fr.CTRL])
    seq = rng.randrange(256) if rng.random() < 0.2 else rng.randrange(12)
    ack = rng.randrange(256) if rng.random() < 0.2 else rng.randrange(12)
    p = bytes(rng.randrange(256) for _ in range(rng.randrange(1, 65))) if t == fr.DATA else b""
    if t == fr.CTRL and rng.random() < 0.3:
        p = bytes([rng.choice([1, 2, 3])])          # RESET, RESET_ACK, unknown code
    w = bytearray(fr.encode(fr.Frame(t, seq, ack, p), fcs))
    if rng.random() < 0.15:
        w[rng.randrange(1, len(w) - 1)] ^= 1 << rng.randrange(8)
    if rng.random() < 0.05:
        del w[rng.randrange(1, len(w)):]
    return bytes(w)


@pytest.mark.parametrize("seed", range(40))
def test_differential_against_c(clib, seed):
    """Drive both engines with the same random stimulus; every output byte and delivery must match."""
    rng = random.Random(seed)
    fcs = fr.CRC32 if seed % 2 else fr.CRC16
    window = 1 + seed % 8
    py, c = PyEnd(window, fcs, 20), CEnd(clib, window, fcs, 20)
    now = 0
    for _ in range(400):
        now += rng.randrange(0, 15)
        op = rng.random()
        if op < 0.03:
            py.ctrl()
            c.ctrl()
        elif op < 0.04:
            py.reset()
            c.reset()
        elif op < 0.07:
            p = rng.random() < 0.5
            py.pause(p)
            c.pause(p)
        elif op < 0.3:
            p = bytes(rng.randrange(256) for _ in range(rng.randrange(1, 65)))
            assert py.send(p, now) == c.send(p, now)
        elif op < 0.85:
            w = _random_wire(rng, fcs)
            py.rx_bytes(w, now)
            c.rx_bytes(w, now)
        else:
            py.poll(now)
            c.poll(now)
        assert py.take_tx() == c.take_tx()
        assert py.take_msgs() == c.take_msgs()
        assert py.reset_acked() == c.reset_acked()
    assert py.stats() == c.stats()


def test_reset_resynchronises_a_fresh_host(clib):
    """A new host (sequence 0) connects to a device that already exchanged 300 messages."""
    dev = CEnd(clib, 8, fr.CRC16, 50)
    old = PyEnd(8, fr.CRC16, 50)
    now = 0
    for i in range(300):
        now += 1
        while old.send(bytes([i & 0xFF]), now) != 0:
            dev.rx_bytes(old.take_tx(), now); old.rx_bytes(dev.take_tx(), now); now += 1
        dev.rx_bytes(old.take_tx(), now); old.rx_bytes(dev.take_tx(), now)
    assert len(dev.take_msgs()) == 300
    new = PyEnd(8, fr.CRC16, 50)
    new.send(b"lost", now)                      # without a reset this is "out of order" at the device
    dev.rx_bytes(new.take_tx(), now)
    assert dev.take_msgs() == []
    new.reset()
    dev.rx_bytes(new.take_tx(), now)
    new.rx_bytes(dev.take_tx(), now)
    assert new.reset_acked()
    for i in range(20):
        assert new.send(bytes([i]), now) == 0
        dev.rx_bytes(new.take_tx(), now); new.rx_bytes(dev.take_tx(), now); now += 1
    assert dev.take_msgs() == [bytes([i]) for i in range(20)]

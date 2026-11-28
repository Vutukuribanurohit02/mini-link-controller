"""Bridge client tests against a software model of the STM32 bridge + FPGA echo."""
import random
import struct
import threading

from mlc_host.bridge import ESC, Bridge, Demux, safe_payload
from mlc_host.cli import main


class FakeBridgePort:
    """Models stm32/bridge/main.c: in-band 7D 7D commands, everything else echoed by the 'FPGA'."""

    def __init__(self):
        self._out = bytearray()
        self._cv = threading.Condition()
        self._state = "data"
        self._cmd = 0
        self._len = 0
        self._pay = bytearray()
        self.forwarded = 0

    def write(self, data):
        for b in data:
            self._byte(b)

    def _emit(self, bs):
        with self._cv:
            self._out += bs
            self._cv.notify()

    def _byte(self, b):
        st = self._state
        if st == "data":
            if b == ESC:
                self._state = "esc"
            else:
                self._fwd(bytes((b,)))
        elif st == "esc":
            if b == ESC:
                self._state = "cmd"
            else:
                self._fwd(bytes((ESC, b)))
                self._state = "data"
        elif st == "cmd":
            self._cmd, self._state = b, "len"
        elif st == "len":
            self._len, self._pay = b, bytearray()
            if b == 0:
                self._do()
            else:
                self._state = "pay"
        else:
            self._pay.append(b)
            if len(self._pay) == self._len:
                self._do()

    def _fwd(self, bs):
        self.forwarded += len(bs)
        self._emit(bs)                     # the FPGA echo task sends it straight back

    def _reply(self, payload):
        self._emit(bytes((ESC, ESC, ord("R"), len(payload))) + payload)

    def _do(self):
        c = chr(self._cmd)
        self._state = "data"
        if c == "P":
            self._reply(struct.pack("<I", 0x00010000))
        elif c == "S":
            self._reply(struct.pack("<12I", self.forwarded, 0, 0, 0, 0, 0, self.forwarded, 0, 0, 0, 0, 0))
        elif c in "FZB":
            self._reply(c.encode())

    def read(self, n):
        with self._cv:
            if not self._out:
                self._cv.wait(timeout=0.02)
            out = bytes(self._out[:n])
            del self._out[:n]
        return out

    def close(self):
        pass


def test_safe_payload_has_no_command_pair():
    d = safe_payload(100000, random.Random(3))
    assert len(d) == 100000
    assert bytes((ESC, ESC)) not in d
    assert d[-1] != ESC


def test_demux_splits_replies_from_data():
    dm = Demux()
    stream = b"ab" + bytes((ESC, 0x5E)) + bytes((ESC, ESC, ord("R"), 2)) + b"xy" + b"cd"
    # feed one byte at a time to exercise every state boundary
    data = b"".join(dm.feed(bytes((b,))) for b in stream)
    assert data == b"ab" + bytes((ESC, 0x5E)) + b"cd"
    assert dm.replies == [b"xy"]


def test_bridge_commands_and_echo_against_model():
    port = FakeBridgePort()
    br = Bridge(port)
    try:
        assert br.ping() == 0x00010000
        br.set_faults(10, 20, 3)
        br.zero()
        data = safe_payload(5000)
        br.write(data)
        got = bytearray()
        for _ in range(500):
            got += br.read_available()
            if len(got) >= len(data):
                break
            threading.Event().wait(0.002)
        assert bytes(got) == data
        assert br.stats().to_fpga.bytes >= len(data)
    finally:
        br.close()


def test_cli_without_args_prints_help(capsys):
    assert main([]) == 0
    assert "bridge" in capsys.readouterr().out

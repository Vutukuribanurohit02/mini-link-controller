"""Client for the STM32 link bridge / fault injector (stm32/bridge).

The bridge forwards bytes between the laptop (ST-LINK virtual COM port) and the FPGA link UART.
Commands travel in-band as ``7D 7D <cmd> <len> <payload>``; that pair never occurs in
HDLC-stuffed link traffic. Replies come back as ``7D 7D 'R' <len> <payload>`` mixed into the
FPGA->laptop byte stream, so :class:`Demux` separates them from link data.

Caveat for raw (unstuffed) test traffic: the data must not contain 7D 7D, or the bridge would
read it as a command. :func:`safe_payload` builds such data.
"""
from __future__ import annotations

import random
import struct
import threading
import time
from dataclasses import dataclass
from typing import Optional

ESC = 0x7D
TO_FPGA = 1
TO_PC = 2
BOTH = 3


@dataclass
class DirStats:
    bytes: int
    flips: int
    drops: int
    rx_overrun: int
    rx_framing: int
    ring_full: int


@dataclass
class BridgeStats:
    to_fpga: DirStats
    to_pc: DirStats


class Demux:
    """Splits the bridge's VCP output into link bytes and command replies."""

    def __init__(self) -> None:
        self._state = 0          # 0 data, 1 saw ESC, 2 saw ESC ESC, 3 got 'R' (len next), 4 payload
        self._need = 0
        self._reply = bytearray()
        self.replies: list[bytes] = []

    def feed(self, chunk: bytes) -> bytes:
        data = bytearray()
        for b in chunk:
            if self._state == 0:
                if b == ESC:
                    self._state = 1
                else:
                    data.append(b)
            elif self._state == 1:
                if b == ESC:
                    self._state = 2
                else:
                    data += bytes((ESC, b))      # an ordinary stuffed pair
                    self._state = 0
            elif self._state == 2:
                self._state = 3 if b == ord("R") else 0
            elif self._state == 3:
                self._need = b
                self._reply = bytearray()
                if b == 0:
                    self.replies.append(b"")
                    self._state = 0
                else:
                    self._state = 4
            else:
                self._reply.append(b)
                if len(self._reply) == self._need:
                    self.replies.append(bytes(self._reply))
                    self._state = 0
        return bytes(data)


class Bridge:
    """Talks to the bridge over a pyserial port; a reader thread demultiplexes the input."""

    def __init__(self, port, vcp_baud: int = 921600) -> None:
        if isinstance(port, str):
            import serial  # pyserial, imported lazily so unit tests can pass a model port

            self.ser = serial.Serial(port, vcp_baud, timeout=0.02)
        else:
            self.ser = port
        self.demux = Demux()
        self._rx = bytearray()
        self._lock = threading.Lock()
        self._stop = False
        self._t = threading.Thread(target=self._reader, daemon=True)
        self._t.start()

    # ---- plumbing ----
    def _reader(self) -> None:
        while not self._stop:
            # read what is already buffered, else block for at most the port timeout on 1 byte:
            # read(4096) would wait the full timeout whenever fewer bytes are pending
            waiting = getattr(self.ser, "in_waiting", 0)
            chunk = self.ser.read(waiting if waiting else 1)
            if chunk:
                data = self.demux.feed(chunk)
                with self._lock:
                    self._rx += data

    def close(self) -> None:
        self._stop = True
        self._t.join(timeout=1)
        self.ser.close()

    def write(self, data: bytes) -> None:
        self.ser.write(data)

    def read_available(self) -> bytes:
        with self._lock:
            out = bytes(self._rx)
            self._rx.clear()
        return out

    def _cmd(self, cmd: str, payload: bytes = b"", timeout: float = 1.0) -> bytes:
        n_before = len(self.demux.replies)
        self.ser.write(bytes((ESC, ESC, ord(cmd), len(payload))) + payload)
        t_end = time.monotonic() + timeout
        while time.monotonic() < t_end:
            if len(self.demux.replies) > n_before:
                return self.demux.replies[n_before]
            time.sleep(0.002)
        raise TimeoutError(f"bridge did not answer '{cmd}'")

    # ---- commands ----
    def ping(self) -> int:
        (ver,) = struct.unpack("<I", self._cmd("P"))
        return ver

    def set_faults(self, flip_ppm: int = 0, drop_ppm: int = 0, seed: int = 1, direction: int = BOTH) -> None:
        self._cmd("F", struct.pack("<BIII", direction, flip_ppm, drop_ppm, seed))

    def stats(self) -> BridgeStats:
        v = struct.unpack("<12I", self._cmd("S"))
        return BridgeStats(DirStats(*v[0:6]), DirStats(*v[6:12]))

    def zero(self) -> None:
        self._cmd("Z")

    def set_link_baud(self, baud: int) -> None:
        self._cmd("B", struct.pack("<I", baud))


def safe_payload(n: int, rng: Optional[random.Random] = None) -> bytes:
    """Random bytes with no 7D 7D pair (which the bridge would treat as a command)."""
    rng = rng or random.Random(1)
    out = bytearray()
    while len(out) < n:
        b = rng.randrange(256)
        if b == ESC and out and out[-1] == ESC:
            continue
        out.append(b)
    if out and out[-1] == ESC:
        out[-1] = 0x00            # a trailing 7D could pair with the next chunk's first byte
    return bytes(out)

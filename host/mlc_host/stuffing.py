"""HDLC-style byte stuffing, matching fw/src/link/mlc_stuff.c."""
from typing import Iterable, List, Optional, Tuple

from .status import Status

FLAG, ESC, XOR = 0x7E, 0x7D, 0x20


def encode(payload: bytes) -> bytes:
    out = bytearray([FLAG])
    for b in payload:
        if b in (FLAG, ESC):
            out += bytes([ESC, b ^ XOR])
        else:
            out.append(b)
    out.append(FLAG)
    return bytes(out)


class Deframer:
    """Byte-at-a-time decoder with the same semantics as mlc_deframer_push()."""

    def __init__(self, max_len: int = 256):
        self.max_len = max_len
        self._buf = bytearray()
        self._state = "hunt"

    def push(self, byte: int) -> Tuple[Optional[bytes], Optional[Status]]:
        if self._state == "hunt":
            if byte == FLAG:
                self._buf.clear()
                self._state = "data"
            return None, None
        if self._state == "escaped":
            if byte == FLAG:
                self._buf.clear()
                self._state = "data"
                return None, Status.E_FRAME_ABORT
            return self._store(byte ^ XOR)
        # data
        if byte == FLAG:
            frame = bytes(self._buf) if self._buf else None
            self._buf.clear()
            return frame, None
        if byte == ESC:
            self._state = "escaped"
            return None, None
        return self._store(byte)

    def _store(self, b: int):
        if len(self._buf) >= self.max_len:
            self._buf.clear()
            self._state = "hunt"
            return None, Status.E_FRAME_TOOLONG
        self._buf.append(b)
        self._state = "data"
        return None, None

    def feed(self, data: Iterable[int]) -> List[bytes]:
        frames = []
        for b in data:
            frame, _ = self.push(b)
            if frame is not None:
                frames.append(frame)
        return frames

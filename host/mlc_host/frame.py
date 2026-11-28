"""Link frame codec (v1), matching fw/src/link/mlc_frame.c."""
from __future__ import annotations

from dataclasses import dataclass

from .crc import crc16_ccitt_false, crc32
from .status import Status
from .stuffing import encode as stuff

VERSION = 1
HDR_LEN = 4
MAX_PAYLOAD = 64
DATA, ACK, NACK, CTRL = 1, 2, 3, 4
CRC16, CRC32 = 0, 1
MAX_RAW = HDR_LEN + MAX_PAYLOAD + 4


def fcs_len(fcs: int) -> int:
    return 4 if fcs == CRC32 else 2


def _fcs(fcs: int, data: bytes) -> bytes:
    if fcs == CRC32:
        return crc32(data).to_bytes(4, "little")
    return crc16_ccitt_false(data).to_bytes(2, "little")


@dataclass
class Frame:
    type: int
    seq: int
    ack: int
    payload: bytes = b""


def encode(f: Frame, fcs: int = CRC16) -> bytes:
    if f.type not in (DATA, ACK, NACK, CTRL) or len(f.payload) > MAX_PAYLOAD:
        raise ValueError("bad frame")
    body = bytes((VERSION << 4 | f.type, f.seq & 0xFF, f.ack & 0xFF, len(f.payload))) + f.payload
    return stuff(body + _fcs(fcs, body))


def decode(raw: bytes, fcs: int = CRC16):
    """Returns (Status, Frame | None) with the same checks, in the same order, as the C code."""
    n = fcs_len(fcs)
    if len(raw) < HDR_LEN + n:
        return Status.E_ARG, None
    if raw[-n:] != _fcs(fcs, raw[:-n]):
        return Status.E_CRC, None
    if raw[0] >> 4 != VERSION:
        return Status.E_VERSION, None
    t = raw[0] & 0x0F
    if t not in (DATA, ACK, NACK, CTRL) or raw[3] != len(raw) - HDR_LEN - n or raw[3] > MAX_PAYLOAD:
        return Status.E_ARG, None
    return Status.OK, Frame(t, raw[1], raw[2], bytes(raw[HDR_LEN:HDR_LEN + raw[3]]))

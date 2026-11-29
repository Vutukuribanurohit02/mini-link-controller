"""Management client: configure / manage / monitor a Mini Link Controller over the link.

Mirror of fw/include/mlc/mlc_mgmt.h. Every link message starts with a channel byte
(0 = data, 1 = management). Request [1][op][tag][args], response [1][op|0x80][tag][status][payload].
"""
from __future__ import annotations

import struct
import time
from dataclasses import dataclass, fields
from typing import Callable, Dict, List, Optional

from . import frame as fr
from .link import Link
from .status import Status

CHAN_DATA = 0
CHAN_MGMT = 1

OP_VERSION = 0x01
OP_GET_STATS = 0x02
OP_GET_HEALTH = 0x03
OP_GET_CONFIG = 0x04
OP_SET_CONFIG = 0x05
OP_RESET_STATS = 0x06
OP_UPDATE = 0x07
OP_RESPONSE = 0x80

# MLC_STAT_* order: mlc_link_stats_t fields, then the API counters
STAT_NAMES = ["tx_data", "tx_retx", "tx_ack", "tx_nack", "rx_frames", "rx_delivered", "rx_dup",
              "rx_out_of_order", "rx_crc_err", "rx_bad_frame", "rx_abort", "rx_ack", "rx_nack",
              "timeouts", "rtt_min_ms", "rtt_max_ms", "rtt_sum_ms", "rtt_samples", "tx_ctrl", "rx_ctrl",
              "rx_busy", "msg_sent", "msg_received", "msg_dropped", "health_changes"]

HEALTH_NAMES = {0: "DOWN", 1: "DEGRADED", 2: "UP"}
HEALTH_FIELDS = ["period_ms", "frames_ok", "frames_bad", "frame_err_ppm", "retx_ppm", "rtt_avg_ms",
                 "ms_since_rx", "drops"]

KEEPALIVE_MS = 500


class MgmtError(Exception):
    def __init__(self, op: int, status: Status, msg: str = "") -> None:
        super().__init__(msg or f"op 0x{op:02x} failed: {status.name}")
        self.op, self.status = op, status


@dataclass
class Config:
    window: int = 8
    fcs: int = fr.CRC16
    rto_ms: int = 100
    keepalive_ms: int = 500
    down_after_ms: int = 2000
    health_period_ms: int = 1000
    degraded_frame_err_ppm: int = 10000
    degraded_retx_ppm: int = 50000
    arq: int = 0                       # 0 Go-Back-N, 1 selective repeat (API 1.1)

    FMT = "<BB6IB"

    def pack(self) -> bytes:
        return struct.pack(self.FMT, *(getattr(self, f.name) for f in fields(self)))

    @classmethod
    def unpack(cls, b: bytes) -> "Config":
        return cls(*struct.unpack(cls.FMT, b[:struct.calcsize(cls.FMT)]))


@dataclass
class Health:
    state: str
    period_ms: int
    frames_ok: int
    frames_bad: int
    frame_err_ppm: int
    retx_ppm: int
    rtt_avg_ms: int
    ms_since_rx: int
    drops: int

    @classmethod
    def unpack(cls, b: bytes) -> "Health":
        v = struct.unpack("<B8I", b[:33])
        return cls(HEALTH_NAMES.get(v[0], f"?{v[0]}"), *v[1:])


class Endpoint:
    """Host side of the link with the same keepalive rule as mlc_api (send a CTRL frame after
    KEEPALIVE_MS without sending), and a management request/response helper."""

    def __init__(self, write: Callable[[bytes], None], read: Callable[[], bytes],
                 window: int = 8, rto_ms: int = 150, clock: Optional[Callable[[], float]] = None,
                 idle: Optional[Callable[[], None]] = None, arq: int = 0) -> None:
        self._write, self._read = write, read
        self._clock = clock or time.monotonic
        self._idle = idle or (lambda: time.sleep(0.0005))
        self.t0 = self._clock()
        self.txbuf = bytearray()
        self.rx: List[bytes] = []
        self.data: List[bytes] = []
        # connect() puts arq in the CTRL RESET, so the device runs the session in the same mode
        self.link = Link(self.txbuf.extend, self.rx.append, window=window, fcs=fr.CRC16, rto_ms=rto_ms, arq=arq)
        self.last_tx = self.now()
        self.tag = 0
        self.timeout_s = 2.0              # per request; raise it on very noisy links

    def now(self) -> int:
        return int((self._clock() - self.t0) * 1000) & 0xFFFFFFFF

    def _flush(self) -> None:
        if self.txbuf:
            self._write(bytes(self.txbuf))
            self.txbuf.clear()
            self.last_tx = self.now()

    def pump(self) -> bool:
        """One pass: read, run timers, keepalive, write. Returns True if bytes arrived."""
        data = self._read()
        if data:
            self.link.rx_bytes(data, self.now())
        self.link.poll(self.now())
        if (self.now() - self.last_tx) & 0xFFFFFFFF >= KEEPALIVE_MS:
            self.link.send_ctrl()
        self._flush()
        return bool(data)

    def connect(self, timeout_s: float = 2.0) -> None:
        """Start a fresh session with the device (both sequence numbers restart at 0)."""
        deadline = self._clock() + timeout_s
        next_try = 0.0
        while not self.link.reset_acked:
            if self._clock() >= next_try:
                self.link.send_reset()
                self._flush()
                next_try = self._clock() + 0.25
            if self._clock() > deadline:
                raise TimeoutError("no answer from the board (is it in link mode? press 'L' in Tera Term)")
            if not self.pump():
                self._idle()
        self.rx.clear()

    def send(self, msg: bytes, timeout_s: Optional[float] = None) -> None:
        timeout_s = self.timeout_s if timeout_s is None else timeout_s
        deadline = self._clock() + timeout_s
        while self.link.window_free() == 0:
            if self._clock() > deadline:
                raise TimeoutError("send window stuck full")
            if not self.pump():
                self._idle()
        self.link.send(msg, self.now())
        self._flush()

    def request(self, op: int, args: bytes = b"", timeout_s: Optional[float] = None, check: bool = True):
        timeout_s = self.timeout_s if timeout_s is None else timeout_s
        self.tag = (self.tag + 1) & 0xFF
        tag = self.tag
        self.send(bytes([CHAN_MGMT, op, tag]) + args, timeout_s)
        deadline = self._clock() + timeout_s
        while True:
            while self.rx:
                m = self.rx.pop(0)
                if m and m[0] == CHAN_MGMT and len(m) >= 4 and m[1] == (op | OP_RESPONSE) and m[2] == tag:
                    st = Status(struct.unpack("<b", m[3:4])[0])
                    if check and st != Status.OK:
                        raise MgmtError(op, st)
                    return st, m[4:]
                if m and m[0] == CHAN_DATA:
                    self.data.append(m)
            if self._clock() > deadline:
                raise TimeoutError(f"no reply to op 0x{op:02x}")
            if not self.pump():
                self._idle()

    # ---- typed calls ----
    def version(self) -> Dict[str, int]:
        _, p = self.request(OP_VERSION)
        v, mx = struct.unpack("<II", p[:8])
        out = {"api_version": v, "major": v >> 16, "minor": (v >> 8) & 0xFF, "patch": v & 0xFF, "max_message": mx}
        if len(p) >= 12:
            out["fw_id"] = struct.unpack("<I", p[8:12])[0]
        return out

    def stats(self) -> Dict[str, int]:
        vals: List[int] = []
        page, pages = 0, 1
        while page < pages:
            _, p = self.request(OP_GET_STATS, bytes([page]))
            got_page, pages, cnt = p[0], p[1], p[2]
            assert got_page == page
            vals += struct.unpack(f"<{cnt}I", p[3:3 + 4 * cnt])
            page += 1
        return dict(zip(STAT_NAMES, vals))

    def health(self) -> Health:
        _, p = self.request(OP_GET_HEALTH)
        return Health.unpack(p)

    def get_config(self) -> Config:
        _, p = self.request(OP_GET_CONFIG)
        return Config.unpack(p)

    def set_config(self, cfg: Config) -> Config:
        st, p = self.request(OP_SET_CONFIG, cfg.pack(), check=False)
        if st != Status.OK:
            raise MgmtError(OP_SET_CONFIG, st, f"board refused the configuration: {st.name} "
                            f"(still in force: window {Config.unpack(p).window})" if p else "")
        return Config.unpack(p)

    def reset_stats(self) -> None:
        self.request(OP_RESET_STATS)

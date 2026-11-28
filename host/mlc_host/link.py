"""Go-Back-N link endpoint in Python, a line-by-line port of fw/src/link/mlc_link.c.

Same wire behaviour as the firmware: 8-bit sequence numbers, window 1..8, cumulative and
piggybacked ACKs, one NACK per gap, retransmit timeout with x2 backoff capped at x8, Karn's rule.
host/tests/test_link_interop.py runs it against the C engine (built as a shared library).
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Callable, List, Optional

from . import frame as fr
from .status import Status
from .stuffing import Deframer

MAX_WINDOW = 8
RTO_MAX_MULT = 8


@dataclass
class LinkStats:
    tx_data: int = 0
    tx_retx: int = 0
    tx_ack: int = 0
    tx_nack: int = 0
    rx_frames: int = 0
    rx_delivered: int = 0
    rx_dup: int = 0
    rx_out_of_order: int = 0
    rx_crc_err: int = 0
    rx_bad_frame: int = 0
    rx_abort: int = 0
    rx_ack: int = 0
    rx_nack: int = 0
    timeouts: int = 0
    tx_ctrl: int = 0
    rx_ctrl: int = 0
    rx_busy: int = 0
    rtt_samples: List[int] = field(default_factory=list)


CTRL_RESET = 0x01
CTRL_RESET_ACK = 0x02


class Link:
    def __init__(self, tx: Callable[[bytes], None], deliver: Callable[[bytes], None],
                 window: int = 8, fcs: int = fr.CRC16, rto_ms: int = 100) -> None:
        if not 1 <= window <= MAX_WINDOW or rto_ms <= 0 or fcs not in (fr.CRC16, fr.CRC32):
            raise ValueError("bad link config")
        self.tx, self.deliver = tx, deliver
        self.window, self.fcs, self.rto_ms = window, fcs, rto_ms
        self.slots: List[Optional[list]] = [None] * MAX_WINDOW   # [sent_at, payload, retx]
        self.base = self.next = 0
        self.timer_on = False
        self.timer_start = 0
        self.rto_cur = rto_ms
        self.rx_expected = 0
        self.nack_sent = False
        self.reset_acked = False
        self.rx_paused = False
        self.deframer = Deframer(fr.MAX_RAW)
        self.stats = LinkStats()

    # ---- helpers ----
    def outstanding(self) -> int:
        return (self.next - self.base) & 0xFF

    def window_free(self) -> int:
        return max(0, self.window - self.outstanding())

    def idle(self) -> bool:
        return self.outstanding() == 0

    def _send_frame(self, t: int, seq: int, payload: bytes = b"") -> None:
        self.tx(fr.encode(fr.Frame(t, seq, self.rx_expected, payload), self.fcs))

    def _send_data(self, seq: int, now: int) -> None:
        s = self.slots[seq % MAX_WINDOW]
        s[0] = now
        self._send_frame(fr.DATA, seq, s[1])

    def _retransmit_all(self, now: int) -> None:
        seq = self.base
        while seq != self.next:
            self.slots[seq % MAX_WINDOW][2] = True
            self._send_data(seq, now)
            self.stats.tx_retx += 1
            seq = (seq + 1) & 0xFF
        self.timer_on = self.outstanding() != 0
        self.timer_start = now

    def _handle_ack(self, ack: int, now: int) -> None:
        adv = (ack - self.base) & 0xFF
        if adv != 0 and adv <= self.outstanding():
            while self.base != ack:
                s = self.slots[self.base % MAX_WINDOW]
                if not s[2]:
                    self.stats.rtt_samples.append((now - s[0]) & 0xFFFFFFFF)
                self.base = (self.base + 1) & 0xFF
            self.rto_cur = self.rto_ms
            self.timer_on = self.outstanding() != 0
            self.timer_start = now

    def _request_resend(self) -> None:
        if not self.nack_sent:
            self.nack_sent = True
            self._send_frame(fr.NACK, 0)
            self.stats.tx_nack += 1

    def _handle_data(self, f: fr.Frame) -> None:
        behind = (self.rx_expected - f.seq) & 0xFF
        if f.seq == self.rx_expected and self.rx_paused:
            self.stats.rx_busy += 1            # no ACK: the peer keeps it and resends
        elif f.seq == self.rx_expected:
            self.rx_expected = (self.rx_expected + 1) & 0xFF
            self.nack_sent = False
            self.stats.rx_delivered += 1
            self.deliver(f.payload)
            self._send_frame(fr.ACK, 0)
            self.stats.tx_ack += 1
        elif 0 < behind <= MAX_WINDOW:
            self.stats.rx_dup += 1
            self._send_frame(fr.ACK, 0)
            self.stats.tx_ack += 1
        else:
            self.stats.rx_out_of_order += 1
            self._request_resend()

    def _handle_frame(self, raw: bytes, now: int) -> None:
        st, f = fr.decode(raw, self.fcs)
        if st == Status.E_CRC:
            self.stats.rx_crc_err += 1
            self._request_resend()
            return
        if st != Status.OK:
            self.stats.rx_bad_frame += 1
            return
        self.stats.rx_frames += 1
        code = f.payload[0] if (f.type == fr.CTRL and f.payload) else 0
        if code == CTRL_RESET:
            self._restart_session()            # its ACK field belongs to the old session
            self._send_frame(fr.CTRL, 0, bytes([CTRL_RESET_ACK]))
            self.stats.tx_ctrl += 1
        elif code == CTRL_RESET_ACK:
            self._restart_session()
            self.reset_acked = True
        else:
            self._handle_ack(f.ack, now)
        if f.type == fr.DATA:
            self._handle_data(f)
        elif f.type == fr.ACK:
            self.stats.rx_ack += 1
        elif f.type == fr.CTRL:
            self.stats.rx_ctrl += 1
        elif f.type == fr.NACK:
            self.stats.rx_nack += 1
            if self.outstanding():
                self._retransmit_all(now)

    # ---- API (mirrors mlc_link_send / rx_bytes / poll / send_ctrl) ----
    def _restart_session(self) -> None:
        self.base = self.next = 0
        self.timer_on = False
        self.rto_cur = self.rto_ms
        self.rx_expected = 0
        self.nack_sent = False

    def send_reset(self) -> None:
        """New session: both sequence numbers restart at 0 (mlc_link_send_reset)."""
        self._restart_session()
        self.reset_acked = False
        self._send_frame(fr.CTRL, 0, bytes([CTRL_RESET]))
        self.stats.tx_ctrl += 1

    def send_ctrl(self) -> None:
        """Keepalive: a CTRL frame carrying the cumulative ACK (mlc_link_send_ctrl)."""
        self._send_frame(fr.CTRL, 0)
        self.stats.tx_ctrl += 1

    def send(self, payload: bytes, now: int) -> Status:
        if not 1 <= len(payload) <= fr.MAX_PAYLOAD:
            return Status.E_ARG
        if self.outstanding() >= self.window:
            return Status.E_NOSPACE
        self.slots[self.next % MAX_WINDOW] = [now, bytes(payload), False]
        self._send_data(self.next, now)
        self.next = (self.next + 1) & 0xFF
        self.stats.tx_data += 1
        if not self.timer_on:
            self.timer_on = True
            self.timer_start = now
        return Status.OK

    def rx_bytes(self, data: bytes, now: int) -> None:
        for b in data:
            raw, err = self.deframer.push(b)
            if raw is not None:
                self._handle_frame(raw, now)
            elif err == Status.E_FRAME_ABORT:
                self.stats.rx_abort += 1
            elif err is not None:
                self.stats.rx_bad_frame += 1

    def poll(self, now: int) -> None:
        if self.timer_on and ((now - self.timer_start) & 0xFFFFFFFF) >= self.rto_cur:
            self.stats.timeouts += 1
            self._retransmit_all(now)
            if self.rto_cur < self.rto_ms * RTO_MAX_MULT:
                self.rto_cur *= 2

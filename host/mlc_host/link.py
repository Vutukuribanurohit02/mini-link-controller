"""Go-Back-N / Selective-Repeat link endpoint in Python, a line-by-line port of fw/src/link/mlc_link.c.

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

MAX_WINDOW = 16
RTO_MAX_MULT = 8
SACK_BYTES = (MAX_WINDOW + 6) // 8
RTO_MIN_MS = 40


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
ARQ_GBN = 0
ARQ_SR = 1


class Link:
    def __init__(self, tx: Callable[[bytes], None], deliver: Callable[[bytes], None],
                 window: int = 8, fcs: int = fr.CRC16, rto_ms: int = 100, arq: int = ARQ_GBN) -> None:
        if not 1 <= window <= MAX_WINDOW or rto_ms <= 0 or fcs not in (fr.CRC16, fr.CRC32) or arq not in (0, 1):
            raise ValueError("bad link config")
        self.arq = arq
        self.tx, self.deliver = tx, deliver
        self.window, self.fcs, self.rto_ms = window, fcs, rto_ms
        self.slots: List[Optional[list]] = [None] * MAX_WINDOW   # [sent_at, payload, retx, sacked]
        self.rx_held: List[Optional[bytes]] = [None] * MAX_WINDOW
        self.base = self.next = 0
        self.timer_on = False
        self.timer_start = 0
        self.rto_cur = rto_ms
        self.rto_base = rto_ms
        self.srtt8 = 0
        self.rttvar4 = 0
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

    def _resend(self, seq: int, now: int) -> None:
        self.slots[seq % MAX_WINDOW][2] = True
        self._send_data(seq, now)
        self.stats.tx_retx += 1

    def _retransmit_all(self, now: int) -> None:
        seq = self.base
        while seq != self.next:
            if self.arq != ARQ_SR or not self.slots[seq % MAX_WINDOW][3]:
                self._resend(seq, now)
            seq = (seq + 1) & 0xFF
        self.timer_on = self.outstanding() != 0
        self.timer_start = now

    def _rto_update(self, rtt: int) -> None:
        if self.srtt8 == 0:
            self.srtt8, self.rttvar4 = rtt * 8, rtt * 2
        else:
            srtt = self.srtt8 // 8
            err = abs(rtt - srtt)
            self.rttvar4 = self.rttvar4 - self.rttvar4 // 4 + err
            self.srtt8 = self.srtt8 - self.srtt8 // 8 + rtt
        rto = self.srtt8 // 8 + max(self.rttvar4, 1)
        self.rto_base = min(max(rto, RTO_MIN_MS), self.rto_ms * RTO_MAX_MULT)

    def _rtt_sample(self, rtt: int) -> None:
        if self.arq == ARQ_SR:
            self._rto_update(rtt)
        self.stats.rtt_samples.append(rtt)

    def _handle_ack(self, ack: int, now: int) -> None:
        adv = (ack - self.base) & 0xFF
        if adv != 0 and adv <= self.outstanding():
            while self.base != ack:
                s = self.slots[self.base % MAX_WINDOW]
                if not s[2] and not s[3]:          # Karn; SACKed frames were sampled then
                    self._rtt_sample((now - s[0]) & 0xFFFFFFFF)
                self.base = (self.base + 1) & 0xFF
            self.rto_cur = self.rto_base
            self.timer_on = self.outstanding() != 0
            self.timer_start = now

    def _request_resend(self) -> None:
        if not self.nack_sent:
            self.nack_sent = True
            self._send_frame(fr.NACK, 0, bytes([self.rx_expected]) if self.arq == ARQ_SR else b"")
            self.stats.tx_nack += 1

    def _send_sack(self) -> None:
        m = 0
        for i in range(MAX_WINDOW - 1):
            if self.rx_held[(self.rx_expected + 1 + i) % MAX_WINDOW] is not None:
                m |= 1 << i
        self._send_frame(fr.ACK, 0, m.to_bytes(SACK_BYTES, "little"))
        self.stats.tx_ack += 1

    def _deliver_in_order(self, p: bytes) -> None:
        self.rx_expected = (self.rx_expected + 1) & 0xFF
        self.nack_sent = False
        self.stats.rx_delivered += 1
        self.deliver(p)

    def _deliver_held(self) -> int:
        n = 0
        while True:
            i = self.rx_expected % MAX_WINDOW
            if self.rx_held[i] is None or self.rx_paused:
                return n
            p, self.rx_held[i] = self.rx_held[i], None
            self._deliver_in_order(p)
            n += 1

    def set_rx_paused(self, paused: bool) -> None:
        """Mirror of mlc_link_set_rx_paused (SR: deliver and ACK what was held while paused)."""
        was, self.rx_paused = self.rx_paused, bool(paused)
        if was and not self.rx_paused and self.arq == ARQ_SR and self._deliver_held():
            self._send_sack()

    def _handle_data_sr(self, f: fr.Frame) -> None:
        ahead = (f.seq - self.rx_expected) & 0xFF
        behind = (self.rx_expected - f.seq) & 0xFF
        if ahead == 0 and self.rx_paused:
            self.stats.rx_busy += 1
        elif ahead == 0:
            self.rx_held[f.seq % MAX_WINDOW] = None     # a held copy is now stale
            self._deliver_in_order(f.payload)
            self._deliver_held()
            self._send_sack()
        elif ahead < MAX_WINDOW:
            i = f.seq % MAX_WINDOW
            if self.rx_held[i] is None:
                self.rx_held[i] = bytes(f.payload)
            self.stats.rx_out_of_order += 1
            self._request_resend()
            self._send_sack()
        elif 0 < behind <= MAX_WINDOW:
            self.stats.rx_dup += 1
            self._send_sack()
        else:
            self.stats.rx_out_of_order += 1

    def _hole_wait_ms(self) -> int:
        w = (self.srtt8 // 8 + self.rttvar4 // 4) if self.srtt8 else self.rto_base // 2
        return max(w, 2)

    def _handle_sack(self, ack: int, mp: bytes, now: int) -> None:
        top = 0
        for i in range(MAX_WINDOW - 1):
            seq = (ack + 1 + i) & 0xFF
            if i // 8 < len(mp) and mp[i // 8] & (1 << (i % 8)) and ((seq - self.base) & 0xFF) < self.outstanding():
                sl = self.slots[seq % MAX_WINDOW]
                if not sl[3] and not sl[2]:
                    self._rtt_sample((now - sl[0]) & 0xFFFFFFFF)
                sl[3] = True
                top = ((seq - self.base) & 0xFF) + 1
        for d in range(top):
            seq = (self.base + d) & 0xFF
            sl = self.slots[seq % MAX_WINDOW]
            if not sl[3] and ((now - sl[0]) & 0xFFFFFFFF) >= self._hole_wait_ms():
                self._resend(seq, now)

    def _handle_data(self, f: fr.Frame) -> None:
        behind = (self.rx_expected - f.seq) & 0xFF
        if f.seq == self.rx_expected and self.rx_paused:
            self.stats.rx_busy += 1            # no ACK: the peer keeps it and resends
        elif f.seq == self.rx_expected:
            self._deliver_in_order(f.payload)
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
            if len(f.payload) >= 2 and f.payload[1] <= ARQ_SR:
                self.arq = f.payload[1]        # the initiator chooses the session's ARQ
            self._restart_session()            # its ACK field belongs to the old session
            self._send_frame(fr.CTRL, 0, bytes([CTRL_RESET_ACK, self.arq]))
            self.stats.tx_ctrl += 1
        elif code == CTRL_RESET_ACK:
            self._restart_session()
            self.reset_acked = True
        else:
            self._handle_ack(f.ack, now)
        if f.type == fr.DATA:
            if self.arq == ARQ_SR:
                self._handle_data_sr(f)
            else:
                self._handle_data(f)
        elif f.type == fr.ACK:
            self.stats.rx_ack += 1
            if self.arq == ARQ_SR and f.payload:
                self._handle_sack(f.ack, f.payload, now)
        elif f.type == fr.CTRL:
            self.stats.rx_ctrl += 1
        elif f.type == fr.NACK:
            self.stats.rx_nack += 1
            if self.arq == ARQ_SR and f.payload:
                seq = f.payload[0]
                if ((seq - self.base) & 0xFF) < self.outstanding() and not self.slots[seq % MAX_WINDOW][3]:
                    self._resend(seq, now)
            elif self.outstanding():
                self._retransmit_all(now)

    # ---- API (mirrors mlc_link_send / rx_bytes / poll / send_ctrl) ----
    def _restart_session(self) -> None:
        self.base = self.next = 0
        self.timer_on = False
        self.rto_base = self.rto_cur = self.rto_ms
        self.srtt8 = self.rttvar4 = 0
        self.rx_expected = 0
        self.nack_sent = False
        self.rx_held = [None] * MAX_WINDOW
        for sl in self.slots:
            if sl is not None:
                sl[3] = False

    def send_reset(self) -> None:
        """New session: both sequence numbers restart at 0 (mlc_link_send_reset)."""
        self._restart_session()
        self.reset_acked = False
        self._send_frame(fr.CTRL, 0, bytes([CTRL_RESET, self.arq]))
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
        self.slots[self.next % MAX_WINDOW] = [now, bytes(payload), False, False]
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
                self.rto_cur = min(self.rto_cur * 2, self.rto_ms * RTO_MAX_MULT)

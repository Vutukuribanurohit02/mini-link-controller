#!/usr/bin/env python3
"""Link-mode vectors for the full-system simulation.

  link_vectors.py gen   OUT.hex   -> what the laptop sends: CTRL RESET (new session), data-channel
                                     messages, then a management VERSION request
  link_vectors.py check OUT.hex   -> decode what the FPGA sent back: every frame must pass its
                                     CRC, the FPGA must answer the RESET, ACK every message, echo the
                                     data messages unchanged and in order, and answer VERSION with
                                     API 1.1.0.
Uses the host package (host/mlc_host), so the TB checks against the same codec the laptop uses.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "host"))
from mlc_host import frame as fr          # noqa: E402
from mlc_host.status import Status        # noqa: E402
from mlc_host.stuffing import Deframer    # noqa: E402

# includes the flag/escape bytes so stuffing is exercised end to end
# byte 0 = channel 0 (data, echoed by the device app)
PAYLOADS = [bytes([0x00, 0x7E, 0x7D, 0x00, 0xFF]) + b"MLC link frame 0",
            bytes(range(64)),
            b"\x00" + b"\x7d\x5e\x7e" * 7]
MGMT_VERSION = bytes([0x01, 0x01, 0x33])          # chan 1, op VERSION, tag 0x33
VERSION_REPLY = bytes([0x01, 0x81, 0x33, 0x00]) + (0x00010100).to_bytes(4, "little") + (64).to_bytes(4, "little")
CTRL_RESET, CTRL_RESET_ACK = 0x01, 0x02
MSGS = PAYLOADS + [MGMT_VERSION]


def gen(path):
    wire = fr.encode(fr.Frame(fr.CTRL, 0, 0x55, bytes([CTRL_RESET])))      # stale ACK field: ignored
    wire += b"".join(fr.encode(fr.Frame(fr.DATA, i, 0, p)) for i, p in enumerate(MSGS))
    Path(path).write_text("\n".join(f"{b:02x}" for b in wire) + "\n")
    print(f"link vectors: RESET + {len(MSGS)} DATA frames ({len(PAYLOADS)} data, 1 mgmt), {len(wire)} wire bytes")


def check(path):
    data = bytes(int(x, 16) for x in Path(path).read_text().split())
    frames, bad, max_ack, echoes, reset_ack, keepalives = 0, 0, 0, {}, 0, 0
    for raw in Deframer(fr.MAX_RAW).feed(data):
        st, f = fr.decode(raw)
        if st != Status.OK:
            bad += 1
            continue
        frames += 1
        max_ack = max(max_ack, f.ack)
        if f.type == fr.DATA:
            echoes.setdefault(f.seq, f.payload)
        elif f.type == fr.CTRL:
            if f.payload[:1] == bytes([CTRL_RESET_ACK]):
                reset_ack += 1
            elif not f.payload:
                keepalives += 1
    n_ok = sum(echoes.get(i) == p for i, p in enumerate(PAYLOADS))
    mgmt_ok = echoes.get(len(PAYLOADS)) == VERSION_REPLY
    ok = bad == 0 and reset_ack == 1 and max_ack == len(MSGS) and n_ok == len(PAYLOADS) and mgmt_ok
    print(f"link check: {len(data)} bytes from FPGA, {frames} frames, {bad} bad, reset ack {reset_ack}, "
          f"acked {max_ack}/{len(MSGS)}, echoed {n_ok}/{len(PAYLOADS)}, mgmt VERSION reply "
          f"{'ok' if mgmt_ok else repr(echoes.get(len(PAYLOADS)))}, keepalives {keepalives} "
          f"-> {'LINK PASS' if ok else 'LINK FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(gen(sys.argv[2]) if sys.argv[1] == "gen" else check(sys.argv[2]))

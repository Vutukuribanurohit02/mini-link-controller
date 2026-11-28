#!/usr/bin/env python3
"""Link-mode vectors for the full-system simulation.

  link_vectors.py gen   OUT.hex   -> stuffed DATA frames seq 0..N-1 (what the laptop would send)
  link_vectors.py check OUT.hex   -> decode what the FPGA sent back: every frame must pass its
                                     CRC, the FPGA must ACK all N frames, and echo the N payloads
                                     back as DATA seq 0..N-1, unchanged and in order.
Uses the host package (host/mlc_host), so the TB checks against the same codec the laptop uses.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "host"))
from mlc_host import frame as fr          # noqa: E402
from mlc_host.status import Status        # noqa: E402
from mlc_host.stuffing import Deframer    # noqa: E402

# includes the flag/escape bytes so stuffing is exercised end to end
PAYLOADS = [bytes([0x7E, 0x7D, 0x00, 0xFF]) + b"MLC link frame 0",
            bytes(range(64)),
            b"\x7d\x5e\x7e" * 7]


def gen(path):
    wire = b"".join(fr.encode(fr.Frame(fr.DATA, i, 0, p)) for i, p in enumerate(PAYLOADS))
    Path(path).write_text("\n".join(f"{b:02x}" for b in wire) + "\n")
    print(f"link vectors: {len(PAYLOADS)} DATA frames, {len(wire)} wire bytes")


def check(path):
    data = bytes(int(x, 16) for x in Path(path).read_text().split())
    frames, bad, max_ack, echoes = 0, 0, 0, {}
    for raw in Deframer(fr.MAX_RAW).feed(data):
        st, f = fr.decode(raw)
        if st != Status.OK:
            bad += 1
            continue
        frames += 1
        max_ack = max(max_ack, f.ack)
        if f.type == fr.DATA:
            echoes.setdefault(f.seq, f.payload)
    ok = bad == 0 and max_ack == len(PAYLOADS) and \
        [echoes.get(i) for i in range(len(PAYLOADS))] == PAYLOADS
    print(f"link check: {len(data)} bytes from FPGA, {frames} frames, {bad} bad, "
          f"acked {max_ack}/{len(PAYLOADS)}, echoed {sum(echoes.get(i) == p for i, p in enumerate(PAYLOADS))}/{len(PAYLOADS)} "
          f"-> {'LINK PASS' if ok else 'LINK FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(gen(sys.argv[2]) if sys.argv[1] == "gen" else check(sys.argv[2]))

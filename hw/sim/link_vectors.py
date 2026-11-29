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


# ---- firmware update phase (after the link check) -------------------------------------------
# The simulated IMEM is a ROM (BOOT_MODE=2), so the loader cannot rewrite it here. The phase checks
# everything else on the real RTL: UPDATE over the link, handover once the reply is ACKed, the loader
# running from data RAM (UART polling, framing, CRC-16), the CRC-32 of instruction memory ('D' over
# the first 1 KB of the running image), the jump to the image ('G') and the reboot that switches
# link mode on by itself. The IMEM writes are covered by host tests and the board.
UPD_SIZE = 1024


def _ldr_frame(ftype, seq, payload=b""):
    from mlc_host.crc import crc16_ccitt_false
    from mlc_host.stuffing import encode
    body = bytes([ord(ftype)]) + seq.to_bytes(2, "little") + payload
    return encode(body + crc16_ccitt_false(body).to_bytes(2, "little"))


def gen_update(build_dir, elf_bin):
    from mlc_host.crc import crc32
    img = Path(elf_bin).read_bytes()[:UPD_SIZE]
    crc = crc32(img)
    req = bytes([0x01, 0x07, 0x44]) + UPD_SIZE.to_bytes(4, "little") + crc.to_bytes(4, "little")
    files = {
        "soc_upd_req.hex": fr.encode(fr.Frame(fr.DATA, len(MSGS), len(MSGS), req)),   # acks the 4 replies
        "soc_upd_ack.hex": fr.encode(fr.Frame(fr.ACK, 0, len(MSGS) + 1, b"")),         # acks the UPDATE reply
        "soc_ldr_in.hex": _ldr_frame("P", 1) + _ldr_frame("D", 2, UPD_SIZE.to_bytes(4, "little") + crc.to_bytes(4, "little"))
                          + _ldr_frame("G", 3),
    }
    for name, data in files.items():
        (Path(build_dir) / name).write_text("\n".join(f"{b:02x}" for b in data) + "\n")
    print(f"update vectors: UPDATE {UPD_SIZE} B, CRC-32 0x{crc:08x} of the running image's first {UPD_SIZE} B")


def check_update(path):
    from mlc_host.crc import crc16_ccitt_false
    p = Path(path)
    data = bytes(int(x, 16) for x in p.read_text().split()) if p.exists() else b""
    oks = set()
    for raw in Deframer(300).feed(data):
        if len(raw) >= 5 and crc16_ccitt_false(raw[:-2]) == int.from_bytes(raw[-2:], "little") and raw[0] == ord("K"):
            oks.add(int.from_bytes(raw[1:3], "little"))
    ok = oks >= {1, 2, 3}
    print(f"loader check: {len(data)} bytes from the loader, OK for ping/verify/go: "
          f"{sorted(oks)} -> {'UPDATE PASS' if ok else 'UPDATE FAIL'}")
    return 0 if ok else 1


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
    reply = echoes.get(len(PAYLOADS)) or b""
    mgmt_ok = len(reply) == 16 and reply[:12] == VERSION_REPLY    # + 4-byte firmware id
    ok = bad == 0 and reset_ack == 1 and max_ack == len(MSGS) and n_ok == len(PAYLOADS) and mgmt_ok
    print(f"link check: {len(data)} bytes from FPGA, {frames} frames, {bad} bad, reset ack {reset_ack}, "
          f"acked {max_ack}/{len(MSGS)}, echoed {n_ok}/{len(PAYLOADS)}, mgmt VERSION reply "
          f"{('ok, firmware id 0x%08x' % int.from_bytes(reply[12:16], 'little')) if mgmt_ok else repr(reply)}, keepalives {keepalives} "
          f"-> {'LINK PASS' if ok else 'LINK FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    if sys.argv[1] == "gen":
        sys.exit(gen(sys.argv[2]))
    if sys.argv[1] == "gen-update":
        sys.exit(gen_update(sys.argv[2], sys.argv[3]))
    if sys.argv[1] == "check-update":
        sys.exit(check_update(sys.argv[2]))
    sys.exit(check(sys.argv[2]))

"""Firmware update over the link: `mlc update --port COM4 --image neorv32_exe.bin`.

1. Check the image: NEORV32 executable header (signature, base address 0, size, checksum).
2. Over the running link (management channel): UPDATE(size, CRC-32). The board answers, waits
   until the answer is acknowledged, then hands over to its RAM-resident loader.
   If no link answers, the loader may already be running (an earlier attempt was cut short),
   so step 3 is tried anyway.
3. Loader protocol (fw/src/update/mlc_ldr_core.h): stop-and-wait chunks with CRC-16, each one
   retried until acknowledged, then 'D' (the board checks the CRC-32 of the whole image it
   wrote) and 'G' (start it).
4. The new firmware boots, switches link mode on by itself, and the tool reconnects and reads
   the firmware id to confirm the board runs the new image.
"""
from __future__ import annotations

import struct
import time
from dataclasses import dataclass
from typing import Callable, Optional

from . import mgmt
from .crc import crc16_ccitt_false, crc32
from .status import Status
from .stuffing import Deframer, encode

NEORV32_SIGNATURE = 0x214F454E
IMEM_SIZE = 64 * 1024
CHUNK = 240


class UpdateError(Exception):
    pass


@dataclass
class Image:
    data: bytes
    crc32: int
    checksum: int


def parse_exe(blob: bytes) -> Image:
    """neorv32_exe.bin: [signature][base][size][~sum of words] + image."""
    if len(blob) < 16:
        raise UpdateError("file too short for a NEORV32 executable")
    sig, base, size, chk = struct.unpack("<4I", blob[:16])
    if sig != NEORV32_SIGNATURE:
        raise UpdateError(f"not a NEORV32 executable (signature 0x{sig:08x})")
    if base != 0:
        raise UpdateError(f"image base 0x{base:08x}: only images for instruction memory at 0 are supported")
    data = blob[16:16 + size]
    if len(data) != size or size == 0 or size % 4 or size > IMEM_SIZE:
        raise UpdateError(f"bad image size {size} (file holds {len(blob) - 16} bytes, max {IMEM_SIZE})")
    total = sum(struct.unpack(f"<{size // 4}I", data)) & 0xFFFFFFFF
    if (~total & 0xFFFFFFFF) != chk:
        raise UpdateError("NEORV32 checksum mismatch: the file is damaged")
    return Image(data, crc32(data), chk)


class LoaderLink:
    """Host side of the loader protocol over a byte stream (write / read_available)."""

    def __init__(self, write: Callable[[bytes], None], read: Callable[[], bytes],
                 clock: Callable[[], float] = time.monotonic, idle: Optional[Callable[[], None]] = None,
                 timeout_s: float = 0.15) -> None:
        self.write, self.read, self.clock = write, read, clock
        self.idle = idle or (lambda: time.sleep(0.0005))
        self.timeout_s = timeout_s
        self.dfr = Deframer(300)
        self.seq = 0
        self.retries = 0
        self.frames = []
        self.ready_seen = False

    def _poll(self) -> None:
        data = self.read()
        if not data:
            self.idle()
        for b in data:
            raw, _ = self.dfr.push(b)
            if raw is not None and len(raw) >= 5:
                body, crc = raw[:-2], raw[-2] | (raw[-1] << 8)
                if crc16_ccitt_false(body) == crc:
                    if body[0] == ord("R"):
                        self.ready_seen = True
                    else:
                        self.frames.append(body)

    def transact(self, ftype: str, payload: bytes = b"", tries: int = 40) -> bytes:
        """Send one frame, wait for its K/E (matching seq); retry on timeout."""
        self.seq = (self.seq + 1) & 0xFFFF
        body = bytes([ord(ftype)]) + struct.pack("<H", self.seq) + payload
        frame = encode(body + struct.pack("<H", crc16_ccitt_false(body)))
        for attempt in range(tries):
            if attempt:
                self.retries += 1
            self.write(frame)
            t_end = self.clock() + self.timeout_s
            while self.clock() < t_end:
                self._poll()
                while self.frames:
                    f = self.frames.pop(0)
                    if len(f) >= 3 and struct.unpack("<H", f[1:3])[0] == self.seq:
                        return f
        raise UpdateError(f"loader did not answer '{ftype}' after {tries} tries")

    def ping(self, tries: int = 20) -> bool:
        try:
            return self.transact("P", tries=tries)[0] == ord("K")
        except UpdateError:
            return False


def flash(ll: LoaderLink, img: Image, log: Callable[[str], None] = print) -> dict:
    t0 = time.monotonic()
    n = len(img.data)
    next_report = 0
    for off in range(0, n, CHUNK):
        r = ll.transact("W", struct.pack("<I", off) + img.data[off:off + CHUNK])
        if r[0] != ord("K"):
            raise UpdateError(f"write at offset {off} refused (code {r[3] if len(r) > 3 else '?'})")
        if off >= next_report:
            log(f"  {off * 100 // n:3d} %  ({off} / {n} bytes, retries so far {ll.retries})")
            next_report += n // 5
    t_write = time.monotonic() - t0
    r = ll.transact("D", struct.pack("<II", n, img.crc32))
    if r[0] != ord("K"):
        raise UpdateError("the board's CRC-32 of the written image does not match: not starting it")
    r = ll.transact("G")
    if r[0] != ord("K"):
        raise UpdateError("the board refused to start the image")
    return {"bytes": n, "write_s": t_write, "kBps": n / t_write / 1000 if t_write else 0.0,
            "retries": ll.retries, "chunks": (n + CHUNK - 1) // CHUNK}


def run(br, image_bytes: bytes, make_endpoint: Callable[[], mgmt.Endpoint], log: Callable[[str], None] = print,
        reconnect_s: float = 8.0) -> dict:
    img = parse_exe(image_bytes)
    log(f"image: {len(img.data)} bytes, CRC-32 0x{img.crc32:08x}, NEORV32 checksum ok")
    result = {"old_fw_id": None, "new_fw_id": None}
    ep = make_endpoint()
    try:
        ep.connect(timeout_s=2.0)
        v = ep.version()
        result["old_fw_id"] = v.get("fw_id")
        log(f"board: API {v['major']}.{v['minor']}.{v['patch']}, firmware id 0x{v.get('fw_id', 0):08x}")
        st, _ = ep.request(mgmt.OP_UPDATE, struct.pack("<II", len(img.data), img.crc32), check=False)
        if st != Status.OK:
            raise UpdateError(f"board refused the update: {st.name}")
        for _ in range(20):                    # let our ACK of the reply reach the board
            ep.pump()
            time.sleep(0.002)
        log("board accepted the update and is switching to its loader")
    except TimeoutError:
        log("no link answer: trying the loader directly (an earlier update may have been cut short)")
    ll = LoaderLink(br.write, br.read_available)
    if not ll.ping():
        raise UpdateError("the loader does not answer")
    log("loader ready: writing the image")
    stats = flash(ll, img, log)
    log(f"written and verified: {stats['bytes']} bytes in {stats['write_s']:.1f} s "
        f"({stats['kBps']:.1f} kB/s, {stats['chunks']} chunks, {stats['retries']} retries); starting it")
    result.update(stats)
    t_end = time.monotonic() + reconnect_s
    while True:
        try:
            ep = make_endpoint()
            ep.connect(timeout_s=2.0)
            v = ep.version()
            result["new_fw_id"] = v.get("fw_id")
            log(f"new firmware is up: API {v['major']}.{v['minor']}.{v['patch']}, firmware id 0x{v.get('fw_id', 0):08x}")
            break
        except TimeoutError:
            if time.monotonic() > t_end:
                raise UpdateError("the new firmware did not come back on the link")
    return result

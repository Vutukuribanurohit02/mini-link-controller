"""Firmware update over the link, end to end against a twin of the board: the real C device app
(mlc_api + mlc_mgmt) hands over to the real loader protocol core (mlc_ldr_core.h) with a 64 KB
array as instruction memory, behind the bridge model with fault injection."""
import ctypes
import random
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

import pytest

from mlc_host import cli, mgmt, update
from mlc_host.bridge import Bridge
from mlc_host.crc import crc32
from test_hil import TwinPort
from test_mgmt_e2e import devlib  # noqa: F401  (fixture)

ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture(scope="module")
def ldrlib():
    cc = shutil.which("cc") or shutil.which("gcc")
    if cc is None:
        pytest.skip("no C compiler")
    out = Path(tempfile.mkdtemp()) / "libldr.so"
    subprocess.run([cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-I", str(ROOT / "fw/src/update"),
                    str(Path(__file__).with_name("c_loader_shim.c")), "-o", str(out)], check=True)
    lib = ctypes.CDLL(str(out))
    lib.ldr_new.restype = ctypes.c_void_p
    for f in ("ldr_free", "ldr_announce"):
        getattr(lib, f).argtypes = [ctypes.c_void_p]
    lib.ldr_rx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
    lib.ldr_take_tx.restype = ctypes.c_size_t
    lib.ldr_take_tx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
    lib.ldr_mem.restype = ctypes.POINTER(ctypes.c_uint8 * 65536)
    lib.ldr_mem.argtypes = [ctypes.c_void_p]
    return lib


def make_exe(size, seed=1):
    rng = random.Random(seed)
    img = bytes(rng.randrange(256) for _ in range(size))
    chk = (~sum(struct.unpack(f"<{size // 4}I", img))) & 0xFFFFFFFF
    return struct.pack("<4I", update.NEORV32_SIGNATURE, 0, size, chk) + img, img


class BoardTwin(TwinPort):
    """App mode: the C device app; UPDATE accepted and ACKed -> loader mode; 'G' -> the new image
    'boots' (a fresh device whose firmware id is the CRC-32 of what the loader wrote)."""

    def __init__(self, devlib, ldrlib, fw_id=0x11111111):
        super().__init__(devlib)
        self.ldrlib, self.ldr, self.booted_image = ldrlib, None, None
        devlib.dev_set_fw.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint]
        devlib.dev_handover.argtypes = [ctypes.c_void_p]
        devlib.dev_set_fw(self.h, fw_id, 65536)

    def _service(self):
        with self.lock:
            if self.ldr is not None:
                buf = ctypes.create_string_buffer(1 << 16)
                n = self.ldrlib.ldr_take_tx(self.ldr, buf, len(buf))
                if n:
                    out = self._faults(buf.raw[:n], 1)
                    if out:
                        self._emit(out)
                return
            super()._service()
            if self.lib.dev_handover(self.h):
                self.ldr = self.ldrlib.ldr_new()
                self.ldrlib.ldr_announce(self.ldr)

    def _fwd(self, bs):
        with self.lock:
            if self.ldr is None:
                return super()._fwd(bs)
            d = self._faults(bs, 0)
            if d and self.ldrlib.ldr_rx(self.ldr, d, len(d)):
                self._service()                              # the final 'K' goes out first
                mem = bytes(self.ldrlib.ldr_mem(self.ldr).contents)
                self.booted_image = mem
                self.ldrlib.ldr_free(self.ldr)
                self.ldr = None
                self.h = self.lib.dev_new(8)                 # the new firmware boots
                self.lib.dev_set_fw(self.h, 0, 65536)
                self.new_mem = mem
            else:
                self._service()


def _run(port, blob):
    br = Bridge(port)
    log = []
    try:
        return update.run(br, blob, lambda: mgmt.Endpoint(br.write, br.read_available, rto_ms=60), log=log.append), log
    finally:
        br.close()


def test_update_end_to_end(devlib, ldrlib):  # noqa: F811
    blob, img = make_exe(20000)
    port = BoardTwin(devlib, ldrlib)
    res, log = _run(port, blob)
    assert port.booted_image[:len(img)] == img
    assert res["old_fw_id"] == 0x11111111 and res["new_fw_id"] == 0
    assert res["retries"] == 0 and res["chunks"] == (20000 + 239) // 240


def test_update_survives_bit_flips(devlib, ldrlib):  # noqa: F811
    blob, img = make_exe(12000, seed=2)
    port = BoardTwin(devlib, ldrlib)
    port.flip = 2000                                       # 0.2 % of bytes, both directions
    res, log = _run(port, blob)
    assert port.booted_image[:len(img)] == img
    assert res["retries"] > 0


def test_loader_rejects_a_corrupted_image_before_starting_it(devlib, ldrlib):  # noqa: F811
    """'D' must fail when what was written is not the announced image: the host must not get to 'G'."""
    blob, img = make_exe(4000, seed=3)
    port = BoardTwin(devlib, ldrlib)
    real = update.flash

    def flash_wrong(ll, im, log=print):
        bad = update.Image(im.data[:100] + bytes([im.data[100] ^ 1]) + im.data[101:], im.crc32, im.checksum)
        return real(ll, bad, log)
    update.flash = flash_wrong
    try:
        with pytest.raises(update.UpdateError, match="CRC-32"):
            _run(port, blob)
    finally:
        update.flash = real
    assert port.booted_image is None and port.ldr is not None      # still in the loader: retry possible


def test_interrupted_update_resumes_in_the_loader(devlib, ldrlib):  # noqa: F811
    blob, img = make_exe(8000, seed=4)
    port = BoardTwin(devlib, ldrlib)
    br = Bridge(port)
    try:
        ep = mgmt.Endpoint(br.write, br.read_available, rto_ms=60)
        ep.connect()
        st, _ = ep.request(mgmt.OP_UPDATE, struct.pack("<II", len(img), crc32(img)), check=False)
        for _ in range(20):
            ep.pump()
        ll = update.LoaderLink(br.write, br.read_available)
        assert ll.ping()
        ll.transact("W", struct.pack("<I", 0) + img[:240])        # host "dies" after one chunk
    finally:
        br.close()
    res, log = _run(port, blob)                                    # a new run finds the loader
    assert any("trying the loader directly" in l for l in log)
    assert port.booted_image[:len(img)] == img


def test_parse_exe_rejects_bad_files():
    blob, _ = make_exe(64)
    update.parse_exe(blob)
    with pytest.raises(update.UpdateError, match="signature"):
        update.parse_exe(b"\0" * 4 + blob[4:])
    with pytest.raises(update.UpdateError, match="checksum"):
        update.parse_exe(blob[:-1] + bytes([blob[-1] ^ 1]))
    with pytest.raises(update.UpdateError, match="base"):
        update.parse_exe(blob[:4] + struct.pack("<I", 0x80000000) + blob[8:])


def test_cli_update(devlib, ldrlib, monkeypatch, tmp_path, capsys):  # noqa: F811
    blob, img = make_exe(6000, seed=5)
    f = tmp_path / "neorv32_exe.bin"
    f.write_bytes(blob)
    port = BoardTwin(devlib, ldrlib, fw_id=0xABCD0001)
    monkeypatch.setattr(cli, "_open", lambda args: Bridge(port))
    assert cli.main(["update", "--port", "SIM", "--image", str(f), "--arq", "gbn", "--flip-ppm", "1000"]) == 0
    out = capsys.readouterr().out
    assert "UPDATE PASS: firmware id 0xabcd0001 -> 0x00000000" in out
    assert port.booted_image[:len(img)] == img

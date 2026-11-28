import random

from mlc_host import Deframer, Status, crc16_ccitt_false, crc32, encode

CHECK = b"123456789"


def test_crc_check_values_match_firmware():
    # Same check values asserted in fw/tests/unit/test_crc.c
    assert crc16_ccitt_false(CHECK) == 0x29B1
    assert crc32(CHECK) == 0xCBF43926


def test_escape_vector_matches_firmware():
    # Same vector as test_special_bytes_are_escaped in fw/tests/unit/test_stuff.c
    assert encode(bytes([0x7E, 0x7D, 0x5E, 0x5D])) == bytes(
        [0x7E, 0x7D, 0x5E, 0x7D, 0x5D, 0x5E, 0x5D, 0x7E])


def test_random_roundtrip():
    rng = random.Random(1234)
    d = Deframer(max_len=300)
    for _ in range(500):
        p = bytes(rng.randrange(256) for _ in range(rng.randrange(1, 300)))
        assert d.feed(encode(p)) == [p]


def test_abort_then_resync():
    d = Deframer()
    out = [d.push(b) for b in [0x7E, 1, 2, 0x7D, 0x7E, 9, 0x7E]]
    assert (None, Status.E_FRAME_ABORT) in out
    assert out[-1] == (bytes([9]), None)

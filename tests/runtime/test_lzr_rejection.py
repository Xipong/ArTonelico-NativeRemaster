"""Reject damaged LZR input at the real decoder boundary, without any game assets."""
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from at1_lzr import decompress_lzr


def stream(modes, payload, output_size):
    flags = bytearray((len(modes) + 3) // 4)
    for i, mode in enumerate(modes):
        flags[i // 4] |= mode << (6 - 2 * (i % 4))
    return b"LZR\0" + struct.pack("<III", 2 * len(modes), len(payload), output_size) + flags + payload


def test_invalid_streams_fail_without_returning_partial_output():
    valid = stream([0, 3], b"A\x00\x15", 6)
    assert decompress_lzr(valid) == b"AAAAAA"
    failures = [
        b"", b"BAD\0" + bytes(12), valid[:-1], valid + b"x",
        stream([0], b"", 1), stream([1], b"\x03ab", 3),
        stream([2], b"\x02", 2), stream([3], b"\x00", 1),
        stream([3], b"\x00\x01", 1), stream([3], b"\x00\x11", 1),
        stream([0, 3], b"A\x00\x21", 2),
        stream([2], b"\x04Z", 3), stream([0], b"A", 2),
        stream([], b"unused", 0), b"LZR\0" + struct.pack("<III", 1, 0, 0) + b"\0",
    ]
    for data in failures:
        with pytest.raises(ValueError):
            decompress_lzr(data)
    with pytest.raises(ValueError):
        decompress_lzr(valid, maximum_size=5)

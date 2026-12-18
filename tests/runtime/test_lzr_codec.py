"""LZR bytes, rejection and wrapper behavior, independent of decoder structure."""
from pathlib import Path
import random
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import at1_lzr as codec
import artonelico_resources as resource


def encoded(modes, payload, size):
    flags = bytearray((len(modes) + 3) // 4)
    for index, mode in enumerate(modes):
        flags[index // 4] |= mode << (6 - (index % 4) * 2)
    return b'LZR\0' + struct.pack('<III', len(modes) * 2, len(payload), size) + flags + payload


class CodecTests(unittest.TestCase):

    def test_partial_control_ignores_unused_pairs_after_literal_groups(self):
        for tail in range(1, 4):
            expected = b"abcdefgh" + b"XYZ"[:tail]
            modes = [0] * len(expected)
            stream = bytearray(encoded(modes, expected, len(expected)))
            # Padding can contain apparent references with no payload.
            stream[18] |= (1 << (2 * (4 - tail))) - 1
            with self.subTest(tail=tail):
                self.assertEqual(codec.decompress_lzr(bytes(stream)), expected)
                self.assertEqual(codec.decompress_lzr(encoded(modes, expected, len(expected))), expected)

    def test_reference_copies_a_prefix_or_repeats_a_partial_period(self):
        for length in range(16):
            expected = b"xyz" + (b"xyz" * 5)[:length]
            stream = encoded([1, 3], b"\x03xyz\x00" + bytes([0x30 | length]), len(expected))
            with self.subTest(length=length):
                self.assertEqual(codec.decompress_lzr(stream), expected)
                with self.assertRaises(resource.FormatError):
                    resource.decompress_lzr(stream, maximum_size=len(expected) - 1)

    def test_generated_token_streams_decode_to_independently_authored_bytes(self):
        rng = random.Random(20261117)
        for trial in range(500):
            modes, payload, expected = [], bytearray(), bytearray()
            for _ in range(rng.randrange(1, 40)):
                mode = rng.randrange(4 if expected else 3)
                modes.append(mode)
                if mode == 0:
                    literal = bytes([rng.randrange(256)])
                    payload.extend(literal)
                    expected.extend(literal)
                elif mode == 1:
                    literal = rng.randbytes(rng.randrange(256))
                    payload.append(len(literal))
                    payload.extend(literal)
                    expected.extend(literal)
                elif mode == 2:
                    count, value = rng.randrange(256), rng.randrange(256)
                    payload.extend((count, value))
                    expected.extend(bytes([value]) * count)
                else:
                    distance = rng.randrange(1, min(len(expected), 4095) + 1)
                    count = rng.randrange(16)
                    payload.extend((distance >> 4, (distance & 15) << 4 | count))
                    # Author the desired bytes from a periodic suffix; no decoder
                    # implementation is loaded or copied to obtain the oracle.
                    suffix = bytes(expected[-distance:])
                    expected.extend((suffix * ((count + distance - 1) // distance))[:count])
            data = encoded(modes, payload, len(expected))
            with self.subTest(trial=trial):
                self.assertEqual(codec.decompress_lzr(data), bytes(expected))
                self.assertEqual(resource.decompress_lzr(data), bytes(expected))

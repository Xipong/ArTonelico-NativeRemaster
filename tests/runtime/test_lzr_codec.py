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

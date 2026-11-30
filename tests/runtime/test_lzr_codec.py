"""LZR bytes, rejection and wrapper behavior, independent of decoder structure."""
from pathlib import Path
import random
import struct
import subprocess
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
    def test_isolated_explicit_spec_import_ignores_path_shadowing(self):
        script = r"""
import importlib.util, pathlib, sys, types
path = pathlib.Path(sys.argv[1])
poison = types.ModuleType('at1_lzr')
def refuse(*args, **kwargs):
    raise AssertionError('wrong decoder imported')
poison.decompress_lzr = refuse
sys.modules['at1_lzr'] = poison
spec = importlib.util.spec_from_file_location('resource_under_test', path)
module = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = module
spec.loader.exec_module(module)
assert module.decompress_lzr(b'LZR\0' + bytes(12)) == b''
assert sys.modules['at1_lzr'] is poison
"""
        result = subprocess.run([sys.executable, '-I', '-c', script,
                                 str(Path(resource.__file__).resolve())],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_literal_repeat_and_overlapping_back_reference(self):
        cases = [
            (encoded([0], b'A', 1), b'A'),
            (encoded([1], b'\x03abc', 3), b'abc'),
            (encoded([2], b'\x04Z', 4), b'ZZZZ'),
            (encoded([0, 3], b'A\x00\x15', 6), b'AAAAAA'),
            (encoded([1, 3], b'\x03abc\x00\x39', 12), b'abcabcabcabc'),
            (encoded([], b'', 0), b''),
            (encoded([1, 2], b'\x00\x00A', 0), b''),
        ]
        for decoder in (codec.decompress_lzr, resource.decompress_lzr):
            for data, expected in cases:
                with self.subTest(decoder=decoder.__module__, data=data):
                    self.assertEqual(decoder(data), expected)
                    self.assertEqual(decoder(data, len(expected)), expected)
                    if expected:
                        with self.assertRaises(ValueError):
                            decoder(data, len(expected) - 1)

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

    def test_invalid_headers_tokens_lengths_and_references_are_rejected(self):
        good = encoded([1], b'\x03abc', 3)
        invalid = [
            b'', b'LZR\0', b'BAD\0' + bytes(12), good + b'x', good[:-1],
            encoded([0], b'', 1),          # missing literal
            encoded([1], b'\x03ab', 3),  # short literal run
            encoded([2], b'\x02', 2),    # missing repeated value
            encoded([3], b'\x00', 1),    # short reference
            encoded([3], b'\x00\x01', 1),  # zero distance
            encoded([3], b'\x00\x11', 1),  # reference before any output
            encoded([0, 3], b'A\x00\x21', 2),  # distance beyond output
            encoded([2], b'\x04Z', 3),   # output overrun
            encoded([0], b'A', 2),        # output underrun
            encoded([], b'leftover', 0),  # unused payload
            b'LZR\0' + struct.pack('<III', 1, 0, 0) + b'\0',  # odd flag count
        ]
        for decoder in (codec.decompress_lzr, resource.decompress_lzr):
            for data in invalid:
                with self.subTest(decoder=decoder.__module__, data=data):
                    with self.assertRaises(ValueError):
                        decoder(data)
            for cut in range(len(good)):
                with self.subTest(decoder=decoder.__module__, cut=cut):
                    with self.assertRaises(ValueError):
                        decoder(good[:cut])

    def test_injected_exception_and_default_value_error(self):
        class Custom(Exception):
            pass
        for data in (b'', encoded([0], b'', 1), encoded([3], b'\x00\x11', 1)):
            with self.assertRaises(Custom):
                codec.decompress_lzr(data, error_type=Custom)
            with self.assertRaises(ValueError):
                codec.decompress_lzr(data)
            with self.assertRaises(resource.FormatError):
                resource.decompress_lzr(data)

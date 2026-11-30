"""Byte-only metadata contract, no game assets or IO provider."""
from pathlib import Path
import struct
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[3] / 'tools'
sys.path.insert(0, str(TOOLS))
from at1_tim2 import inspect_tim2

class LegacyError(ValueError):
    pass


def picture(alignment=0, count=1):
    stride = 16 if alignment == 0 else 128
    out = bytearray(b'TIM2' + bytes([4, alignment]) + struct.pack('<H', count) + bytes(8))
    for i in range(count):
        out.extend(bytes((-len(out)) % stride))
        p = bytearray(48)
        struct.pack_into('<IIIHH4BHHQQ', p, 0, 52, 0, 4, 48, 0, 0, 1, 0, 3, 1, 1, 123, 456)
        out.extend(p + b'RGBA')
    return bytes(out)


class Inspection(unittest.TestCase):
    def test_exact_metadata(self):
        for alignment in (0, 1):
            for count in (1, 2, 3):
                data = picture(alignment, count)
                result = inspect_tim2(data)
                self.assertEqual(result['pixel_decode'], 'not_requested')
                self.assertEqual(len(result['pictures']), count)
                for i, row in enumerate(result['pictures']):
                    self.assertEqual(row, dict(ordinal=i, offset=(16+64*i if alignment==0 else 128*(i+1)), size=52,
                        width=1, height=1, mipmaps=1, image_type=3, clut_type=0, clut_colors=0,
                        picture_format=0, image_bytes=4, clut_bytes=0, tex0='000000000000007b', tex1='00000000000001c8'))

    def test_errors_and_custom_type(self):
        cases = [(b'', 'invalid TIM2 header'), (b'NOPE'+bytes(12), 'invalid TIM2 header'),
                 (b'TIM2'+bytes([4,0])+bytes(10), 'invalid TIM2 picture count')]
        data = bytearray(picture())
        struct.pack_into('<I', data, 16, 53)
        cases.append((bytes(data), 'invalid TIM2 picture bounds'))
        data = bytearray(picture(1)); data[6:8] = b'\x02\0'
        cases.append((bytes(data), 'truncated TIM2 picture header'))
        for data, expected in cases:
            with self.subTest(expected=expected):
                with self.assertRaisesRegex(LegacyError, '^'+expected+'$'):
                    inspect_tim2(data, error_type=LegacyError)

    def test_unsupported_and_opaque(self):
        for v,a in ((2,0),(4,2)):
            data = b'TIM2'+bytes([v,a])+bytes(10)
            self.assertEqual(inspect_tim2(data), {'format':'TIM2','pixel_decode':'unsupported','reason':'version/alignment'})
        data = bytearray(picture()); data[35] = 255
        self.assertEqual(inspect_tim2(bytes(data))['pictures'][0]['image_type'],255)

    def test_registry_reports_the_same_metadata_and_format_errors(self):
        from asset_registry import tim2_metadata
        from artonelico_resources import FormatError
        for alignment in (0, 1):
            for count in (1, 2, 3):
                data = picture(alignment, count)
                self.assertEqual(tim2_metadata(data), inspect_tim2(data))
        with self.assertRaises(FormatError):
            tim2_metadata(b'')

    def test_trailing_bytes_and_inspection_do_not_change_the_payload(self):
        for alignment in (0, 1):
            data = bytearray(picture(alignment, 3))
            original = bytes(data)
            expected = inspect_tim2(original)
            for suffix in (b'', b'\0' * 19, b'TIM2' * 12):
                candidate = data + suffix
                self.assertEqual(inspect_tim2(candidate), expected)
                self.assertEqual(candidate, original + suffix)
            self.assertEqual(data, original)

    def test_each_truncated_picture_is_rejected(self):
        for alignment in (0, 1):
            data = picture(alignment, 3)
            for size in range(len(data)):
                with self.subTest(alignment=alignment, size=size):
                    with self.assertRaises(ValueError):
                        inspect_tim2(data[:size])

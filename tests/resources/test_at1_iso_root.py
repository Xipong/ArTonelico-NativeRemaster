"""Shared bounded root parser: byte-identical extraction, synthetic bytes only."""
import importlib.util
from pathlib import Path
import struct
import unittest

TOOLS = Path(__file__).resolve().parents[2] / 'tools'
spec = importlib.util.spec_from_file_location('iso_test', TOOLS / 'at1_iso_root.py')
iso = importlib.util.module_from_spec(spec)
spec.loader.exec_module(iso)

class Reader:
    def __init__(self, image):
        self.image = bytes(image)
        self.logical_bytes = len(image)
        self.reads = []
    def read(self, offset, length):
        if offset < 0 or length < 0 or offset + length > self.logical_bytes:
            raise ValueError('bounded read')
        self.reads.append((offset, length))
        return self.image[offset:offset + length]

def image(name=b'RPK.BIN;1', length=123, flags=0):
    data = bytearray(40 * 2048)
    data[16*2048:16*2048+7] = b'\x01CD001\x01'
    struct.pack_into('<I', data, 16*2048+158, 20)
    struct.pack_into('<I', data, 16*2048+166, 2048)
    at = 20*2048
    data[at] = 33 + len(name)
    struct.pack_into('<I', data, at+2, 30)
    struct.pack_into('<I', data, at+10, length)
    data[at+25] = flags
    data[at+32] = len(name)
    data[at+33:at+33+len(name)] = name
    return data

class IsoTests(unittest.TestCase):
    def test_bounded_root_only(self):
        reader = Reader(image())
        self.assertEqual(iso.root_files(reader), {'RPK.BIN': (30*2048, 123, False)})
        self.assertTrue(all(any(start <= offset and offset + size <= start + 2048
                                for start in (16*2048, 20*2048))
                            for offset, size in reader.reads))
    def test_multi_extent_and_bounds(self):
        for data in (image(flags=128), image(length=999999)):
            with self.assertRaises(ValueError):
                iso.root_files(Reader(data))
    def test_invalid_pvd(self):
        data = image(); data[16*2048] = 0
        with self.assertRaisesRegex(ValueError, 'PVD'):
            iso.root_files(Reader(data))
    def test_duplicate(self):
        data=image(); at=20*2048; n=data[at]
        data[at+n:at+n+n]=data[at:at+n]
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            iso.root_files(Reader(data))
if __name__ == '__main__': unittest.main()

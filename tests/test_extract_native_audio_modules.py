"""Synthetic sparse discs: no retail modules or full-disc identity assertion."""
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

SPEC = importlib.util.spec_from_file_location('extract_modules', Path(__file__).resolve().parents[1] / 'tools/extract_native_audio_modules.py')
m = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(m)


class ExtractModulesTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.pak, self.elf, self.out = [self.root / x for x in ('disc.at1pak', 'boot.elf', 'modules.fp')]
        elf = bytearray(9974324)
        struct.pack_into('<III', elf, 0x3ed364 - 0xff000, 0x909c98, 597831, 182272)
        self.elf.write_bytes(elf)
        self.pin = patch.object(m, 'ELF_SHA256', hashlib.sha256(elf).hexdigest())
        self.pin.start()
        self.addCleanup(self.pin.stop)
        self.blocks = {}
        def put(at, data):
            while data:
                i, within = divmod(at, m.BLOCK)
                n = min(len(data), m.BLOCK-within)
                self.blocks.setdefault(i, bytearray(m.BLOCK))[within:within+n] = data[:n]
                data, at = data[n:], at+n
        self.put = put
        pvd = bytearray(m.SECTOR)
        pvd[:7] = b'\x01CD001\x01'
        struct.pack_into('<I', pvd, 158, 32)
        struct.pack_into('<I', pvd, 166, m.SECTOR)
        put(16*m.SECTOR, pvd)
        def row(name, sector, length):
            name = name.encode()
            data = bytearray(34+len(name))
            data[0], data[32] = len(data), len(name)
            data[33:33+len(name)] = name
            struct.pack_into('<I', data, 2, sector)
            struct.pack_into('<I', data, 10, length)
            return data
        put(32*m.SECTOR, row('SLPS_256.04;1',100,len(elf))+row('RPK.BIN;1',10000,1366632448))
        put(100*m.SECTOR, elf)
        self.payload = (bytes(range(256))*712)  # 182272 bytes, deliberately synthetic
        self.offset = (10000+597831)*m.SECTOR
        put(self.offset, self.payload)
        self.save()

    def save(self):
        count = (m.ISO_BYTES+m.BLOCK-1)//m.BLOCK
        at = 128+count*16
        index, content = bytearray(), []
        self.offsets = {}
        for i in range(count):
            data = self.blocks.get(i)
            if data is None:
                index += m.ENTRY.pack(0,0,0)
            else:
                self.offsets[i] = at
                index += m.ENTRY.pack(at,len(data),zlib.crc32(data))
                content.append(data)
                at += len(data)
        with self.pak.open('wb') as f:
            f.write(m.HEADER.pack(m.MAGIC,1,128,m.SECTOR,m.BLOCK,m.ISO_BYTES,count,128,128+count*16,bytes.fromhex(m.ISO_SHA256),bytes(40)))
            f.write(index)
            for data in content:
                f.write(data)

    def extract(self):
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            m.extract(self.pak,self.elf,self.out)
        return json.loads(stream.getvalue())

    def test_exact_slice_and_read_only(self):
        before = [hashlib.sha256(p.read_bytes()).digest() for p in (self.pak,self.elf)]
        receipt = self.extract()
        self.assertEqual(self.out.read_bytes(),self.payload)
        self.assertEqual(receipt['rpk_relative_offset'],1224357888)
        self.assertEqual(receipt['length'],182272)
        self.assertEqual(receipt['sha256'],hashlib.sha256(self.payload).hexdigest())
        self.assertIn('whole disc SHA not recalculated',receipt['verification'])
        self.assertEqual(before,[hashlib.sha256(p.read_bytes()).digest() for p in (self.pak,self.elf)])

    def test_no_overwrite(self):
        self.out.write_bytes(b'keep')
        with self.assertRaises(FileExistsError): self.extract()
        self.assertEqual(self.out.read_bytes(),b'keep')

    def test_accessed_crc_rejected_before_output(self):
        with self.pak.open('r+b') as f:
            f.seek(self.offsets[self.offset//m.BLOCK]); f.write(b'bad')
        with self.assertRaisesRegex(ValueError,'CRC'): self.extract()
        self.assertFalse(self.out.exists())

    def test_wrong_external_boot(self):
        self.elf.write_bytes(b'wrong')
        with self.assertRaisesRegex(ValueError,'boot.elf'): self.extract()
        self.assertFalse(self.out.exists())

    def test_wrong_embedded_boot_even_with_valid_crc(self):
        self.put(100*m.SECTOR,b'wrong'); self.save()
        with self.assertRaisesRegex(ValueError,'disc boot mismatch'): self.extract()
        self.assertFalse(self.out.exists())

    def test_wrong_header_identity(self):
        with self.pak.open('r+b') as f:
            f.seek(56); f.write(bytes(32))
        with self.assertRaisesRegex(ValueError,'disc identity'): self.extract()
        self.assertFalse(self.out.exists())

    def test_truncated_payload(self):
        with self.pak.open('r+b') as f: f.truncate(self.pak.stat().st_size-1)
        with self.assertRaisesRegex(ValueError,'extent'): self.extract()
        self.assertFalse(self.out.exists())

    def test_wrong_root_binding(self):
        elf = bytearray(self.elf.read_bytes()); elf[0x3ed364-0xff000] ^= 1
        self.elf.write_bytes(elf)
        with patch.object(m,'ELF_SHA256',hashlib.sha256(elf).hexdigest()):
            with self.assertRaisesRegex(ValueError,'binding drift'): self.extract()
        self.assertFalse(self.out.exists())

if __name__ == '__main__': unittest.main()

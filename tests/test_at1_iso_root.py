"""Shared bounded root parser: byte-identical extraction, synthetic bytes only."""
import ast
import importlib.util
from pathlib import Path
import struct
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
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
        self.assertEqual(reader.reads, [(16*2048, 2048), (20*2048, 2048)])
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
    def test_audio_spec_import_uses_shared_parser(self):
        spec=importlib.util.spec_from_file_location('audio_test', TOOLS/'extract_native_audio_modules.py')
        module=importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
        self.assertEqual(module.root_files(Reader(image())), iso.root_files(Reader(image())))

    def test_audio_isolated_import_and_missing_sibling(self):
        import subprocess, sys, tempfile, shutil
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder)
            for name in ('extract_native_audio_modules.py','at1_pak.py','at1_iso_root.py'):
                shutil.copyfile(TOOLS/name,root/name)
            script=("import importlib.util,sys; p=list(sys.path); "
                    "s=importlib.util.spec_from_file_location('audio_isolated',sys.argv[1]); "
                    "m=importlib.util.module_from_spec(s);s.loader.exec_module(m); "
                    "assert sys.path==p; assert '_at1_iso_root_boundary' not in sys.modules")
            command=[sys.executable,'-I','-c',script,str(root/'extract_native_audio_modules.py')]
            good=subprocess.run(command,capture_output=True,text=True)
            self.assertEqual(good.returncode,0,good.stderr)
            (root/'at1_iso_root.py').unlink()
            bad=subprocess.run(command,capture_output=True,text=True)
            self.assertNotEqual(bad.returncode,0)
            self.assertIn('at1_iso_root.py',bad.stderr)

if __name__ == '__main__': unittest.main()

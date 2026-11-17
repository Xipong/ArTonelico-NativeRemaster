"""Shared Python container contract; synthetic bytes, no game assets."""
import hashlib
import importlib.util
from pathlib import Path
import random
import struct
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
def tool(name):
    spec = importlib.util.spec_from_file_location(name, TOOLS / (name + '.py'))
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result

class SharedPakTests(unittest.TestCase):
    def test_sparse_roundtrip_and_both_legacy_imports(self):
        builder, extractor = tool('build_game_data'), tool('extract_native_audio_modules')
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            original = bytes(range(256))*256 + bytes(65536) + b'x'*2048
            source, target = root/'source.iso', root/'disc.at1pak'
            source.write_bytes(original)
            builder.write_pak(source, target)
            for module in (builder, extractor):
                reader = module.PakReader(target)
                try:
                    self.assertEqual(reader.hashes(), (hashlib.sha256(target.read_bytes()).hexdigest(), hashlib.sha256(original).hexdigest()))
                    rng = random.Random(42)
                    for _ in range(256):
                        start = rng.randrange(len(original)+1)
                        size = rng.randrange(min(4096,len(original)-start)+1)
                        self.assertEqual(reader.read(start,size),original[start:start+size])
                    for offset,size in [(-1,0),(0,-1),(len(original),1),(len(original)+1,0)]:
                        with self.assertRaises(ValueError): reader.read(offset,size)
                finally: reader.close()
            self.assertEqual(source.read_bytes(),original)
            raw=target.read_bytes()
            for change in ('reserved','trailing','crc','size'):
                damaged=bytearray(raw)
                if change=='reserved': damaged[127]=1
                if change=='trailing': damaged+=b'x'
                if change=='crc': damaged[-1]^=1
                if change=='size': struct.pack_into('<I',damaged,136,1)
                target.write_bytes(damaged)
                for module in (builder,extractor):
                    with self.assertRaises(ValueError):
                        reader=None
                        try:
                            reader=module.PakReader(target)
                            reader.hashes()
                        finally:
                            if reader: reader.close()

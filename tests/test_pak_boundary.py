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

class DeliveryTests(unittest.TestCase):
    def test_v2_requires_reader_and_legacy_v1_remains_readable(self):
        package = tool('package_port')
        valid = {'size': 42, 'sha256': '1'*64}
        package.validate_game_data_producers({'format':'at1-native-game-data-v1','producer_script':valid})
        record = {'format':'at1-native-game-data-v2','producer_script':valid,'producer_reader':valid}
        package.validate_game_data_producers(record)
        for invalid in (None, {}, {'size':True,'sha256':'1'*64}, {'size':0,'sha256':'1'*64}, {'size':42,'sha256':'bad'}):
            with self.assertRaises(Exception):
                package.validate_game_data_producers({**record,'producer_reader':invalid})

    def test_missing_sibling_refused_before_executing_validator(self):
        package = tool('package_port')
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp); (root/'tools').mkdir()
            (root/'tools/build_game_data.py').write_text("raise AssertionError('must not execute')")
            with self.assertRaises(Exception) as error:
                package.validate_game_data_dir(root,root)
            self.assertNotIsInstance(error.exception,AssertionError)
            self.assertIn('at1_pak', str(error.exception))

    def test_source_archive_inventory_preserves_standalone_importer(self):
        package = tool('package_port')
        self.assertEqual(package.game_data_source_tools(b'class PakReader: pass'), ('tools/build_game_data.py',))
        self.assertEqual(package.game_data_source_tools((TOOLS/'build_game_data.py').read_bytes()),
                         ('tools/build_game_data.py','tools/at1_pak.py'))

    def test_actual_source_closure_branch_current_and_legacy(self):
        import ast, io, zipfile
        package=tool('package_port')
        tree=ast.parse((TOOLS/'package_port.py').read_text())
        verify=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='verify_archive')
        branches=[n for n in ast.walk(verify) if isinstance(n,ast.If) and isinstance(n.test,ast.Name) and n.test.id=='game_data_runtime']
        self.assertEqual(len(branches),1)
        code=compile(ast.fix_missing_locations(ast.Module(body=branches,type_ignores=[])),'actual-source-closure','exec')
        for builder,helper_required in [(b'class PakReader: pass',False),((TOOLS/'build_game_data.py').read_bytes(),True)]:
            encoded=io.BytesIO()
            with zipfile.ZipFile(encoded,'w') as archive: archive.writestr('tools/build_game_data.py',builder)
            with zipfile.ZipFile(encoded) as archive:
                required=set();scope=dict(game_data_runtime=True,archive=archive,names=set(archive.namelist()),required=required,game_data_source_tools=package.game_data_source_tools)
                exec(code,scope)
                self.assertEqual('tools/at1_pak.py' in required,helper_required)
                self.assertIn('tools/build_game_data.py',required)
                self.assertIn('upstream/runtime/runtime/src/disc.cpp',required)

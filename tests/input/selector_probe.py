"""Source-bound choice and menu contracts with private, PC-bounded EE handlers."""
import os
from pathlib import Path
import shutil
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, WARNINGS, run_native
from retail_test_inputs import private_path


class SelectorProbe:
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage; AGENT_OUT_DIR required')
        cls.out = Path(os.environ['AGENT_OUT_DIR']) / cls.name
        cls.cxx = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx:
            raise unittest.SkipTest('existing C++20 compiler unavailable')

    def execute(self, name, sources, *flags):
        program = NativeProgram(sources, includes=('native', 'tests', 'upstream/runtime/runtime/include', self.out),
                                flags=('-O1', *WARNINGS, *flags), compiler=self.cxx)
        run_native(program.build(self.out / name), timeout=120)

    def test_public_contract(self):
        self.execute('public', self.sources, *self.flags)

    def handlers(self, words, result, **groups):
        elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
        if elf is None or not elf.is_file() or any(not os.getenv(name) for name in (
                'AT1_TRANSLATOR', 'AT1_ENTRIES', 'AT1_GENERATED')):
            self.skipTest('private retail translation inputs unavailable')
        emit_fixture(self.out, {
            'native_confirm': [(0x11e830, 0x11e934), (0x11efac, 0x11efbc)],
            'native_geometry': [(0x2bedc0, 0x2bedf4)],
            'native_result': result,
            **groups,
        }, namespace=self.name, boundary=self.name + '_call', elf=elf)
        data = elf.read_bytes()
        for pc, word in words.items():
            self.assertEqual(struct.unpack_from('<I', data, pc-0xff000)[0], word, hex(pc))
        return data

    def exact_contract(self):
        self.execute('native', self.sources, *self.flags, '-DAT1_NATIVE', '-Wno-unused-label', '-Wno-unused-parameter')

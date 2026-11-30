import hashlib
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import shlex
import sys
import tempfile
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[2] / 'tools'
sys.path.insert(0, str(TOOLS))
import prepare_native_audio_irx as m


def synthetic_irx(words=(0x03e00008, 0)):
    """Our own minimal R3000 JR RA program, not a game-derived fixture."""
    code = struct.pack('<%dI' % len(words), *words)
    header = bytearray(52)
    header[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHHHHH', header, 16, 0xff80, 8, 1, 0, 52, 84+len(code), 1, 52, 32, 1, 40, 1, 0)
    return bytes(header)+struct.pack('<8I', 1, 84, 0, 0, len(code), len(code), 5, 4)+code+bytes(40)


class PrepareNativeIrxTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.pack, self.out = self.root/'modules.fp', self.root/'generated'
        self.pack.write_bytes(b'not the retail input')

    def test_bad_pin_before_output(self):
        with self.assertRaisesRegex(ValueError,'pinned retail pack'):
            m.prepare(self.pack,self.out)
        self.assertFalse(self.out.exists())

    def test_same_size_bad_hash(self):
        self.pack.write_bytes(bytes(m.PACK_SIZE))
        with self.assertRaisesRegex(ValueError,'pinned retail pack'): m.prepare(self.pack,self.out)
        self.assertFalse(self.out.exists())

    def test_oversized_input(self):
        self.pack.write_bytes(bytes(m.PACK_SIZE+1))
        with self.assertRaises(ValueError): m.prepare(self.pack,self.out)
        self.assertFalse(self.out.exists())

    def test_synthetic_strict_translation(self):
        with patch.object(m,'pinned_module',return_value=synthetic_irx()):
            result = m.prepare(self.pack,self.out,shutil.which('g++'))
        self.assertEqual(result['functions'],1)
        self.assertEqual(result['rejected_functions'],0)
        self.assertFalse(result['native_transport_enabled'])
        self.assertEqual((self.out/'.gitignore').read_text(),'*\n')
        root=TOOLS.parent
        compiled=subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-fsyntax-only',
                                 '-I'+str(root/'third_party/bozo_native_irx/include'),
                                 '-I'+str(root/'upstream/runtime/runtime/include'),
                                 '-I'+str(root/'upstream/runtime/runtime/src'),
                                 str(self.out/'cri_adxi_iop.cpp')],capture_output=True,text=True)
        self.assertEqual(compiled.returncode,0,compiled.stdout+compiled.stderr)

    def test_existing_output_unchanged(self):
        self.out.mkdir(); (self.out/'keep').write_text('keep')
        with patch.object(m,'pinned_module',return_value=synthetic_irx()):
            with self.assertRaises(FileExistsError): m.prepare(self.pack,self.out)
        self.assertEqual((self.out/'keep').read_text(),'keep')

    def test_unsafe_load_delay_fails_closed(self):
        # lw v0,0(a0); addu v1,v0,zero: old-value load delay cannot be ignored.
        with patch.object(m,'pinned_module',return_value=synthetic_irx((0x8c820000,0x00401821,0x03e00008,0))):
            with self.assertRaisesRegex(ValueError,'rejected functions'): m.prepare(self.pack,self.out)
        self.assertFalse(self.out.exists())
        self.assertEqual(list(self.root.glob('.native-irx-*')),[])

    def test_compiler_failure_leaves_no_output(self):
        with patch.object(m,'pinned_module',return_value=synthetic_irx()):
            with self.assertRaises(FileNotFoundError): m.prepare(self.pack,self.out,'compiler-that-does-not-exist')
        self.assertFalse(self.out.exists())

    @unittest.skipUnless(os.environ.get('AT1_MODULES_FP'), 'private retail input not supplied')
    def test_private_retail_qualification(self):
        result = m.prepare(Path(os.environ['AT1_MODULES_FP']),self.out,shutil.which('g++'))
        self.assertEqual(result['functions'],312)
        self.assertEqual(result['import_stubs'],44)
        self.assertEqual(len(result['imports']),10)
        self.assertEqual(hashlib.sha256((self.out/'cri_adxi.irx').read_bytes()).hexdigest(),m.MODULE_SHA256)
        self.assertFalse(result['native_transport_enabled'])

if __name__ == '__main__': unittest.main()

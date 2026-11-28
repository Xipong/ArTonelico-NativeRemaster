"""Production HP/MP reconstruction. No retail assets or Windows runtime needed."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
class OriginalFont(unittest.TestCase):
    def test_native(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe=Path(tmp)/'original-font'
            subprocess.run([os.environ.get('CXX','c++'),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I',str(ROOT/'native'),str(ROOT/'tests/ui/native_original_font_tests.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
    def test_canonical_source(self):
        self.assertTrue((ROOT/'native/at1_battle_glyphs.hpp').is_file())
        self.assertFalse((ROOT/'upstream/runtime/runtime/include/at1_battle_glyphs.hpp').exists())
if __name__=='__main__':unittest.main()

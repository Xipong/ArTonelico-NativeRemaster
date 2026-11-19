"""Synthetic source packs exercise real selection code without original assets."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class ResourceSelection(unittest.TestCase):
    def test_complete_source_choices_and_bounded_pack(self):
        compiler=os.environ.get('CXX','g++')
        if not shutil.which(compiler):self.skipTest('C++20 compiler unavailable')
        with tempfile.TemporaryDirectory(prefix='at1-source-selection-') as temporary:
            work=Path(temporary);binary=work/'selection'
            subprocess.run([compiler,'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),
                str(ROOT/'tests/resource_selection_cpu.cpp'),'-o',str(binary)],check=True,timeout=90)
            result=subprocess.run([str(binary),str(work/'pack')],text=True,capture_output=True,timeout=30)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('resource source choices PASS',result.stdout)

    def test_canonical_source_selection_header(self):
        self.assertEqual((ROOT/'native/at1_resource_selection.hpp').read_bytes(),
                         (ROOT/'upstream/runtime/runtime/include/at1_resource_selection.hpp').read_bytes())

if __name__=='__main__':unittest.main()

"""Bounded CPU-only recipe bridge and actual private AOT consumer witnesses.
No game, Windows, GPU, user data, installs or persistent proprietary outputs.
"""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from recipe_source import RUNTIME, RECIPE_STATE, STANDALONE_CASES, SHA, retail_recipe_bodies

PROJECT = Path(__file__).resolve().parents[2]
class RecipeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory(dir=os.environ.get('AGENT_OUT_DIR'))
        cls.addClassCleanup(work.cleanup)
        cls.out = Path(work.name)
        cls.cxx=os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx:
            raise unittest.SkipTest('existing C++20 compiler unavailable')
        sys.path.insert(0,str(PROJECT/'tools'))
        sys.path.insert(0, str(PROJECT/'tests'))
        from retail_test_inputs import private_path
        cls.elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
        cls.generated = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
        for key, path in (('AT1_GENERATED', cls.generated), ('AT1_ELF', cls.elf)):
            if key in os.environ and (path is None or not path.exists()):
                raise FileNotFoundError(f'{key} does not exist: {path}')

    def test_exact_native_chain(self):
        if not (self.elf and self.elf.is_file() and self.generated and self.generated.is_dir()):
            self.skipTest('private exact-retail ELF/AOT unavailable: no native/game PASS')
        bodies = retail_recipe_bodies(self.generated, self.elf)
        harness=self.out/'recipe-pointer-private.cpp'
        harness.write_text(RUNTIME + RECIPE_STATE + STANDALONE_CASES + '\n' + bodies)
        binary=self.out/'recipe-pointer-private'
        self.run_checked([self.cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter',
                          '-I'+str(PROJECT/'tests'),'-I'+str(PROJECT/'native'),'-I'+str(PROJECT/'upstream/runtime/runtime/include'), '-I'+str(PROJECT/'upstream/runtime/core/runtime/include'),
                          PROJECT/'native/at1_recipe_pointer.cpp',harness,'-o',binary])
        print(self.run_checked([binary,self.elf]),end='')

    def test_instrumentation_binding_and_refusal(self):
        if not (self.elf and self.elf.is_file() and self.generated and self.generated.is_dir()):
            self.skipTest('private exact-retail ELF/AOT unavailable')
        from native_compilation_fixture import compilation, compile_sources
        from native_sources import DESKTOP_SOURCES
        output = self.out / 'recipe-instrumented'
        product = compilation('recipe_pointer', raw=self.generated, elf=self.elf)
        product.write(output)
        self.assertTrue(set(DESKTOP_SOURCES) <= product.sources.keys())
        from items_kernel_sources import ITEMS_KERNEL_INCLUDES
        for name in ('unit_0071.cpp', 'unit_0005.cpp', 'unit_0007.cpp',
                     'unit_0010.cpp', 'unit_0084.cpp', 'unit_0085.cpp'):
            self.run_checked([self.cxx, '-std=c++20', '-fsyntax-only', *ITEMS_KERNEL_INCLUDES, output/name])
        with self.assertRaisesRegex(ValueError, 'raw translation'):
            compile_sources(output, self.elf)
        with self.assertRaisesRegex(ValueError, 'existing output'):
            compilation('recipe_pointer', raw=self.generated, elf=self.elf).write(output)
        self.assertEqual(hashlib.sha256(self.elf.read_bytes()).hexdigest(),SHA)
        print('authenticated raw compiler prefix; complete hook syntax; repeated admission/publication refused PASS')

    @staticmethod
    def run_checked(args):
        p=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=120)
        if p.returncode:
            raise AssertionError(f'exit={p.returncode}\n{p.stdout}\n{p.stderr}')
        return p.stdout

if __name__=='__main__':
    unittest.main(verbosity=2)


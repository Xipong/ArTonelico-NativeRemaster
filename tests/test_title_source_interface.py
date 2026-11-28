"""Title root, Load, Extra and session parity through one sanitized CPU fixture."""
from pathlib import Path
import importlib.util
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


def module(name,path):
    spec=importlib.util.spec_from_file_location(name,path);value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value


class TitleSourceInterface(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:raise unittest.SkipTest('existing C++20 compiler unavailable')
        tmp=tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.binary=Path(tmp.name)/'source-ui'
        subprocess.run([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all',
            '-I'+str(ROOT/'native'),str(ROOT/'tests/title_source_interface.cpp'),
            '-o',str(cls.binary)],check=True,timeout=60)

    def run_case(self, mode, marker):
        env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
        p=subprocess.run([str(self.binary),mode],capture_output=True,text=True,timeout=30,env=env)
        self.assertEqual(p.returncode,0,p.stdout+p.stderr)
        self.assertIn(marker,p.stdout)

    def test_title_root(self):
        self.run_case('root','title source equivalence PASS')

    def test_title_extra(self):
        self.run_case('extra','title Extra source equivalence PASS')

    def test_title_load(self):
        self.run_case('load','title Load source equivalence PASS')

    def test_title_session(self):
        self.run_case('session','title session equivalence PASS')


class TitleSourceOwnership(unittest.TestCase):
    def test_component_source_ownership(self):
        build=module('source_ui_build',ROOT/'tools/build_windows.py')
        pointer=module('source_ui_pointer',ROOT/'tools/instrument_pointer_units.py')
        cmake=(ROOT/'upstream/runtime/CMakeLists.txt').read_text()
        for name in ('at1_title_source.hpp','at1_source_title_session.hpp'):
            with self.subTest(header=name):
                self.assertFalse((ROOT/'upstream/runtime/runtime/include'/name).exists())
                public='native/'+name
                self.assertEqual(build.DESKTOP_NATIVE_SOURCES[public],public)
                self.assertIn(public,pointer.DESKTOP_SOURCES)
                self.assertIn('${AT1_NATIVE_SOURCE_DIR}/'+name,cmake)


if __name__=='__main__':unittest.main()

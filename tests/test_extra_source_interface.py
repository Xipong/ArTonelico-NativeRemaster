"""Independent Extra and Music Hall source parity oracles; one CPU harness."""
from pathlib import Path
import importlib.util, os, shutil, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[1]
def module(name,path):
    spec=importlib.util.spec_from_file_location(name,path);value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value
class ExtraSourceInterface(unittest.TestCase):
    def test_exact_legacy_source_observation(self):
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:self.skipTest('existing C++20 compiler unavailable')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source-ui'
            p=subprocess.run([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/extra_source_interface.cpp'),'-o',str(binary)],capture_output=True,text=True,timeout=60)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
            p=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30,env=env)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr);self.assertIn('Extra source equivalence PASS',p.stdout)
            self.assertIn('Music source parity PASS',p.stdout)
    def test_component_source_ownership(self):
        self.assertFalse((ROOT/'upstream/runtime/runtime/include/at1_extra_source.hpp').exists())
        build=module('source_ui_build',ROOT/'tools/build_windows.py');pointer=module('source_ui_pointer',ROOT/'tools/instrument_pointer_units.py')
        self.assertEqual(build.DESKTOP_NATIVE_SOURCES['native/at1_extra_source.hpp'],'native/at1_extra_source.hpp')
        self.assertIn('native/at1_extra_source.hpp',pointer.DESKTOP_SOURCES)
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/at1_extra_source.hpp',(ROOT/'upstream/runtime/CMakeLists.txt').read_text())
        for header in ('at1_source_media.hpp','at1_source_ram_view.hpp','at1_title_source.hpp','at1_source_ui.hpp','at1_source_menu_registry.hpp','at1_ui_owner.hpp'):
            name='native/'+header
            self.assertIn(name,pointer.DESKTOP_SOURCES)
            self.assertEqual(build.DESKTOP_NATIVE_SOURCES[name],name)
            self.assertEqual(build.RECIPE_DESKTOP_NATIVE_SOURCES[name],name)
            self.assertFalse((ROOT/'upstream/runtime/runtime/include'/header).exists())
if __name__=='__main__':unittest.main()

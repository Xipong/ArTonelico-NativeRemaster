"""Behavior-preserving retail selector/popup extraction; no game inputs required."""
from pathlib import Path
import importlib.util, os, shutil, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[1]
def module(name,path):
    spec=importlib.util.spec_from_file_location(name,path);value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value
class MenuRegistryComponents(unittest.TestCase):
    def test_legacy_registry_and_identity_abi(self):
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:self.skipTest('existing C++20 compiler unavailable')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source-ui'
            p=subprocess.run([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/menu_registry_components.cpp'),'-o',str(binary)],capture_output=True,text=True,timeout=60)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
            p=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30,env=env)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr);self.assertIn('menu registry equivalence PASS',p.stdout)
    def test_component_mirror_and_staging_contract(self):
        build=module('menu_registry_build',ROOT/'tools/build_windows.py');pointer=module('menu_registry_pointer',ROOT/'tools/instrument_pointer_units.py')
        for name in ('at1_ui_owner.hpp','at1_source_menu_registry.hpp'):
            self.assertEqual((ROOT/'native'/name).read_bytes(),(ROOT/'upstream/runtime/runtime/include'/name).read_bytes())
            self.assertEqual(build.DESKTOP_NATIVE_SOURCES['native/'+name],'runtime/include/'+name)
            self.assertIn('native/'+name,pointer.DESKTOP_SOURCES)
        identity=(ROOT/'native/at1_ui_owner.hpp').read_text()
        self.assertNotIn('#include',identity);self.assertNotIn('0x',identity)
if __name__=='__main__':unittest.main()

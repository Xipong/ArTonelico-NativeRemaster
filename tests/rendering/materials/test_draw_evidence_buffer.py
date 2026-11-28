"""Behavior-preserving retail selector/popup extraction; no game inputs required."""
from pathlib import Path
import importlib.util, os, shutil, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[3]
def module(name,path):
    spec=importlib.util.spec_from_file_location(name,path);value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value
class DrawEvidenceBuffer(unittest.TestCase):
    def test_exhaustive_storage_transition_parity(self):
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:self.skipTest('existing C++20 compiler unavailable')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source-ui'
            p=subprocess.run([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/rendering/materials/draw_evidence_buffer.cpp'),'-o',str(binary)],capture_output=True,text=True,timeout=60)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
            p=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30,env=env)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr);self.assertIn('draw evidence parity PASS',p.stdout)
    def test_component_source_ownership(self):
        self.assertFalse((ROOT/'upstream/runtime/runtime/include/at1_draw_evidence_buffer.hpp').exists())
        build=module('source_ui_build',ROOT/'tools/build_windows.py');pointer=module('source_ui_pointer',ROOT/'tools/instrument_pointer_units.py')
        self.assertEqual(build.DESKTOP_NATIVE_SOURCES['native/at1_draw_evidence_buffer.hpp'],'native/at1_draw_evidence_buffer.hpp')
        self.assertIn('native/at1_draw_evidence_buffer.hpp',pointer.DESKTOP_SOURCES)
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/at1_draw_evidence_buffer.hpp',(ROOT/'upstream/runtime/CMakeLists.txt').read_text())
if __name__=='__main__':unittest.main()

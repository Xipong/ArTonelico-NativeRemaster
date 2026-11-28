"""Behavior-preserving retail selector/popup extraction; no game inputs required."""
from pathlib import Path
import importlib.util, os, shutil, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[2]
def module(name,path):
    spec=importlib.util.spec_from_file_location(name,path);value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value
class UiTraceSinkComponents(unittest.TestCase):
    def test_legacy_trace_equivalence(self):
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:self.skipTest('existing C++20 compiler unavailable')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source-ui'
            p=subprocess.run([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/ui/ui_trace_sink_components.cpp'),'-Wl,--wrap=fwrite','-o',str(binary)],capture_output=True,text=True,timeout=60)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
            p=subprocess.run([str(binary),str(Path(tmp)/'outputs')],capture_output=True,text=True,timeout=30,env=env)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr);self.assertIn('bounded trace equivalence PASS',p.stdout)
    def test_component_source_ownership(self):
        self.assertFalse((ROOT/'upstream/runtime/runtime/include/at1_bounded_jsonl_sink.hpp').exists())
        build=module('source_ui_build',ROOT/'tools/build_windows.py');pointer=module('source_ui_pointer',ROOT/'tools/instrument_pointer_units.py')
        self.assertEqual(build.DESKTOP_NATIVE_SOURCES['native/at1_bounded_jsonl_sink.hpp'],'native/at1_bounded_jsonl_sink.hpp')
        self.assertIn('native/at1_bounded_jsonl_sink.hpp',pointer.DESKTOP_SOURCES)
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/at1_bounded_jsonl_sink.hpp',(ROOT/'upstream/runtime/CMakeLists.txt').read_text())
if __name__=='__main__':unittest.main()

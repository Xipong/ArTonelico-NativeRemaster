"""Execute passive trace/reset behavior and a broken source-binding control."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
MODULES=tuple(path.name for path in (ROOT/'native').glob('at1_audio_*.inc'))

class TraceModules(unittest.TestCase):

    def test_staged_trace_semantics_and_binding_mutant(self):
        spec=importlib.util.spec_from_file_location('capture',ROOT/'tests/native_music_trace_acceptance.py')
        capture=importlib.util.module_from_spec(spec);spec.loader.exec_module(capture)
        runtime=ROOT/'upstream/runtime/runtime'
        with tempfile.TemporaryDirectory() as td:
            td=Path(td)
            # Compile the canonical composition, using project headers and
            # the runtime ABI. Private fragments are copied only for mutation.
            for name in ('at1_native_music.cpp',*MODULES):
                (td/name).write_bytes((ROOT/'native'/name).read_bytes())
            exe=td/'trace'
            def compile_trace():
                subprocess.run(['g++','-std=c++20','-O0','-Wall','-Wextra','-Werror',
                    '-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-I'+str(runtime/'include'),'-I'+str(ROOT/'native'),str(ROOT/'tests/native_music_trace.cpp'),
                    str(td/'at1_native_music.cpp'),'-o',str(exe)],check=True)
            compile_trace()
            for mode in capture.MODES:
                with self.subTest(mode=mode):
                    result=subprocess.run([str(exe),mode],capture_output=True,timeout=10)
                    self.assertEqual(result.returncode,0,result.stderr.decode())
                    # Existing assertions cover CPU/RAM invariance, poll and
                    # control capacity, invalid pointers, clocks and reset.
                    capture.consume(mode,result.stdout)
            trace=td/'at1_audio_trace.inc'
            code=trace.read_text()
            target='stats.enabled = sha == retail_sha256;'
            self.assertEqual(code.count(target),1)
            trace.write_text(code.replace(target,'stats.enabled = !sha.empty();',1))
            compile_trace()
            mutant=subprocess.run([str(exe),'reset'],capture_output=True,text=True,timeout=10)
            self.assertNotEqual(mutant.returncode,0,'trace ELF-binding mutation must be observable')
            self.assertIn('wrong ELF accepted',mutant.stderr)


    def test_production_source_compiles_with_runtime_include_path(self):
        runtime=ROOT/'upstream/runtime/runtime'
        subprocess.run(['g++','-std=c++20','-fsyntax-only','-I'+str(runtime/'include'),
                        str(ROOT/'native/at1_native_music.cpp')],check=True)

if __name__=='__main__':unittest.main()

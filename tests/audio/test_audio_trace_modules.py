"""Current split trace modules retain one owner and the passive capture contract."""
import importlib.util
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
MODULES=('at1_audio_guest_read.inc','at1_audio_trace.inc',
         'at1_audio_replacement.inc','at1_audio_adx.inc','at1_audio_loop.inc')

class TraceModules(unittest.TestCase):
    def test_current_module_composition(self):
        native=ROOT/'native'
        source=(native/'at1_native_music.cpp').read_text()
        includes=r'^#include "(at1_audio_[^"]+\.inc)"$'
        self.assertEqual(tuple(re.findall(includes,source,re.MULTILINE)),MODULES)
        modules={name:(native/name).read_text() for name in MODULES}
        for module in modules.values():
            self.assertEqual(re.findall(includes,module,re.MULTILINE),[])
        read=modules['at1_audio_guest_read.inc']
        trace=modules['at1_audio_trace.inc']
        self.assertEqual(read.count('bool word('),1)
        self.assertNotIn('bool word(',trace)
        self.assertEqual(trace.count('void snapshot('),1)
        self.assertNotIn('ReplacementBinding',trace)
        self.assertNotIn('LoopOwner',trace)
        self.assertNotIn('decode_adx_',trace)
        # Pair/block EE costs and the final seed write belong to the live
        # adapter; the independent codec no longer owns block cycle counters.
        for marker in ('c.budget-=38+','c.budget-=80+',
                       'c.budget-=24+16*43+3*int(block.clipped_samples);',
                       'c.budget-=52+16*87+3*int(l.clipped_samples+r.clipped_samples);',
                       '&rh.next_seed,2'):
            self.assertEqual(modules['at1_audio_adx.inc'].count(marker),1,marker)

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

    def test_single_owner_fragment_inventory(self):
        headers=('at1_native_music.hpp','at1_audio_codec.hpp','at1_audio_contract.hpp',
                 'at1_audio_trace.hpp','at1_audio_loop_contract.hpp')
        for name,directory in [('at1_native_music.cpp','src'),
                               *((name,'include') for name in (*headers,*MODULES))]:
            self.assertTrue((ROOT/'native'/name).is_file())
            self.assertFalse((ROOT/'upstream/runtime/runtime'/directory/name).exists())
        for tool in ('build_windows.py','package_port.py','instrument_audio_units.py'):
            text=(ROOT/'tools'/tool).read_text()
            for name in MODULES:
                self.assertIn(name,text)
        cmake=(ROOT/'upstream/runtime/CMakeLists.txt').read_text()
        for name in headers:
            self.assertIn('${AT1_NATIVE_SOURCE_DIR}/'+name,cmake)

    def test_production_source_compiles_with_runtime_include_path(self):
        runtime=ROOT/'upstream/runtime/runtime'
        subprocess.run(['g++','-std=c++20','-fsyntax-only','-I'+str(runtime/'include'),
                        str(ROOT/'native/at1_native_music.cpp')],check=True)

if __name__=='__main__':unittest.main()

"""Trace extraction must not alter the established adapter implementation."""
import hashlib
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]

class TraceModules(unittest.TestCase):
    def test_exact_extraction(self):
        native=ROOT/'native'
        source=(native/'at1_native_music.cpp').read_text()
        for name in ('at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc'):
            marker='#include \"'+name+'\"\n'
            self.assertEqual(source.count(marker),1)
            # The replacement include has a separator newline already present in its body.
            marker += '\n' if name=='at1_audio_replacement.inc' else ''
            source=source.replace(marker,(native/name).read_text(),1)
        read=(native/'at1_audio_guest_read.inc').read_text()
        trace=(native/'at1_audio_trace.inc').read_text()
        prefix='// Private shared RAM-only read. Included once by at1_native_music.cpp.\nnamespace {\n'
        self.assertTrue(read.startswith(prefix));self.assertTrue(read.endswith('}\n'))
        read=read[len(prefix):-2]
        prefix='// Passive trace state and implementation; single-TU owner, not a second runtime.\n'
        self.assertTrue(trace.startswith(prefix));trace=trace[len(prefix):]
        self.assertEqual(trace.count('void snapshot('),1)
        restored_trace=trace.replace('void snapshot(',read+'void snapshot(',1)
        marker='// Composition order preserves one owner and all original hook call sites.\n#include "at1_audio_guest_read.inc"\n#include "at1_audio_trace.inc"\n\n'
        self.assertEqual(source.count(marker),1)
        restored=source.replace(marker,restored_trace,1)
        # Approved pre-refactor adapter. Future behavior edits must deliberately
        # update this migration witness, not silently drop a moved body/state.
        self.assertEqual(hashlib.sha256(restored.encode()).hexdigest(),
                         '81c2da2bbb59d4680ec69a91704c84ef441d055c36c0613a931489af9375f30e')
        self.assertNotIn('ReplacementBinding',trace)
        self.assertNotIn('LoopOwner',trace)
        self.assertNotIn('decode_adx_',trace)
        # Differential mutation targets remain in the expanded single source TU.
        for marker in ('c.budget-=38+','c.budget-=80+','block.cycles=24;',
                       'c.budget-=l.cycles+r.cycles+20;','&rh.next_seed,2'):
            self.assertIn(marker,source)

    def test_runtime_mirrors_and_fragment_inventory(self):
        for name,directory in [('at1_native_music.cpp','src'),
                               ('at1_audio_guest_read.inc','include'),('at1_audio_trace.inc','include')]:
            self.assertEqual((ROOT/'native'/name).read_bytes(),
                (ROOT/'upstream/runtime/runtime'/directory/name).read_bytes())
        for tool in ('build_windows.py','package_port.py','instrument_audio_units.py','verify_ru_source_build.py'):
            text=(ROOT/'tools'/tool).read_text()
            for name in ('at1_audio_guest_read.inc','at1_audio_trace.inc'):
                self.assertIn(name,text)

    def test_staged_source_compiles_without_canonical_include_path(self):
        import subprocess
        runtime=ROOT/'upstream/runtime/runtime'
        subprocess.run(['g++','-std=c++20','-fsyntax-only','-I'+str(runtime/'include'),
                        str(runtime/'src/at1_native_music.cpp')],check=True)

if __name__=='__main__':unittest.main()

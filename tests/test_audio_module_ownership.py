"""Private audio modules keep separate state owners and exact runtime mirrors."""
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]

class Ownership(unittest.TestCase):
    def test_modules_and_inventory(self):
        for name in ('at1_audio_replacement.inc','at1_audio_loop.inc'):
            self.assertEqual((ROOT/'native'/name).read_bytes(),
                             (ROOT/'upstream/runtime/runtime/include'/name).read_bytes())
            for tool in ('build_windows.py','package_port.py','instrument_audio_units.py','verify_ru_source_build.py'):
                self.assertIn(name,(ROOT/'tools'/tool).read_text())
        replacement=(ROOT/'native/at1_audio_replacement.inc').read_text()
        loop=(ROOT/'native/at1_audio_loop.inc').read_text()
        for name in ('replacement_bindings','replacement_provider','replacement_left','replacement_right'):
            self.assertIn(name,replacement)
            self.assertNotIn(name,loop)
        for name in ('loop_owners','loop_records','loop_stats'):
            self.assertIn(name,loop)
            self.assertNotIn(name,replacement)
        source=(ROOT/'native/at1_native_music.cpp').read_text()
        self.assertLess(source.index('#include "at1_audio_guest_read.inc"'),
                        source.index('#include "at1_audio_replacement.inc"'))
        for function in ('configure_replacement','replacement_observe','LoopMapper::consume','loop_capture_observe'):
            self.assertNotIn(function,source)

if __name__=='__main__':unittest.main()

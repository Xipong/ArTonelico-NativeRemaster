"""ADX extraction keeps API exports and explicit negative mutation targets."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import subprocess
import tempfile
import unittest
from audio_adapter_source import adapter_source, mutate_adapter
ROOT=Path(__file__).resolve().parents[2]
BLOCK_MUTATIONS=(
    ('c.budget-=24+16*43+3*int(block.clipped_samples);',
     'c.budget-=23+16*43+3*int(block.clipped_samples);'),
    ('c.budget-=52+16*87+3*int(l.clipped_samples+r.clipped_samples);',
     'c.budget-=51+16*87+3*int(l.clipped_samples+r.clipped_samples);'),
    ('&rh.next_seed,2','&lh.next_seed,2'),
)

class AdxModule(unittest.TestCase):

    def test_live_block_cost_and_seed_mutants_fail_cpu_ram_differential(self):
        # The codec split moved EE timing back into the adapter. Exercise the
        # actual new mutation sites against the existing frozen reference, with
        # full CPU/RAM equality and transactional rejection assertions intact.
        original=(ROOT/'native/at1_audio_adx.inc').read_text()
        with tempfile.TemporaryDirectory() as temp:
            temp=Path(temp);module=temp/'at1_audio_adx.inc';exe=temp/'adapter'
            def run(code):
                module.write_text(code)
                subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror',
                    '-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-I'+str(temp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'tests'),
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    str(ROOT/'tests/audio/audio_codec_adapter_cpu.cpp'),'-o',str(exe)],check=True)
                return subprocess.run([str(exe)],capture_output=True,text=True,timeout=30)
            result=run(original)
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertIn('200 full CPU/RAM cases',result.stdout)
            for old,new in BLOCK_MUTATIONS:
                with self.subTest(target=old):
                    self.assertEqual(original.count(old),1)
                    mutant=run(original.replace(old,new,1))
                    self.assertNotEqual(mutant.returncode,0,
                                        'wrong adapter timing/seed must change the CPU/RAM result')
                    self.assertIn('Assertion',mutant.stderr)


if __name__=='__main__':unittest.main()

"""ADX extraction keeps API exports and explicit negative mutation targets."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from audio_adapter_source import adapter_source, mutate_adapter
ROOT=Path(__file__).resolve().parents[1]
BLOCK_MUTATIONS=(
    ('c.budget-=24+16*43+3*int(block.clipped_samples);',
     'c.budget-=23+16*43+3*int(block.clipped_samples);'),
    ('c.budget-=52+16*87+3*int(l.clipped_samples+r.clipped_samples);',
     'c.budget-=51+16*87+3*int(l.clipped_samples+r.clipped_samples);'),
    ('&rh.next_seed,2','&lh.next_seed,2'),
)

class AdxModule(unittest.TestCase):
    def test_targets_are_not_silent_noops(self):
        source=adapter_source(ROOT)
        self.assertNotRegex(source,r'(?m)^#include "at1_audio_[^"]+\.inc"')
        self.assertEqual(source.count('#include "at1_audio_codec.hpp"'),1)
        for old,new in [('c.budget-=38+','c.budget-=37+'),('c.budget-=80+','c.budget-=79+'),
                        *BLOCK_MUTATIONS]:
            changed=mutate_adapter(ROOT,old,new)
            self.assertNotEqual(source,changed)
            self.assertEqual(changed,source.replace(old,new,1))
        with self.assertRaises(ValueError): mutate_adapter(ROOT,'absent-ADX-target','different')
        with self.assertRaises(ValueError): mutate_adapter(ROOT,'return true;','return false;')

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
                    str(ROOT/'tests/audio_codec_adapter_cpu.cpp'),'-o',str(exe)],check=True)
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

    def test_staged_api_symbols_and_mirror(self):
        runtime=ROOT/'upstream/runtime/runtime'
        self.assertEqual((ROOT/'native/at1_audio_adx.inc').read_bytes(),
                         (runtime/'include/at1_audio_adx.inc').read_bytes())
        with tempfile.TemporaryDirectory() as temp:
            temp=Path(temp);reference=temp/'expanded.cpp';reference.write_text(adapter_source(ROOT))
            objects=[]
            for name,source,include in [('staged',runtime/'src/at1_native_music.cpp',runtime/'include'),
                                        ('expanded',reference,ROOT/'native')]:
                obj=temp/(name+'.o')
                subprocess.run(['g++','-std=c++20','-O0','-c','-I'+str(include),
                                '-I'+str(runtime/'include'),str(source),'-o',str(obj)],check=True)
                symbols=subprocess.check_output(['nm','-g','-C','--defined-only',str(obj)],text=True)
                objects.append(sorted(line.split(maxsplit=1)[1] for line in symbols.splitlines()
                                      if 'ps2::at1_native_music::' in line))
            self.assertTrue(objects[0]);self.assertEqual(*objects)
            for name in ('decode_adx_pair','decode_adx_stereo_pair','decode_adx_mono_block','decode_adx_stereo_block'):
                self.assertTrue(any(name+'(ps2::Cpu&)' in s for s in objects[0]),name)

if __name__=='__main__':unittest.main()

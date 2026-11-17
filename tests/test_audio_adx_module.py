"""ADX extraction keeps API exports and explicit negative mutation targets."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from audio_adapter_source import adapter_source, mutate_adapter
ROOT=Path(__file__).resolve().parents[1]

class AdxModule(unittest.TestCase):
    def test_targets_are_not_silent_noops(self):
        source=adapter_source(ROOT)
        self.assertNotIn('#include "at1_audio_',source)
        for old,new in [('c.budget-=38+','c.budget-=37+'),('c.budget-=80+','c.budget-=79+'),
                        ('block.cycles=24;','block.cycles=23;'),
                        ('c.budget-=l.cycles+r.cycles+20;','c.budget-=l.cycles+r.cycles+19;'),
                        ('&rh.next_seed,2','&lh.next_seed,2')]:
            changed=mutate_adapter(ROOT,old,new)
            self.assertNotEqual(source,changed)
            self.assertEqual(changed,source.replace(old,new,1))
        with self.assertRaises(ValueError): mutate_adapter(ROOT,'absent-ADX-target','different')
        with self.assertRaises(ValueError): mutate_adapter(ROOT,'return true;','return false;')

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

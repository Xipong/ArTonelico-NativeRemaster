"""Opt-in scalar clock ledger and actual SPU2 DMA/tick/sink fixture."""
import os,shlex,shutil,subprocess,tempfile,unittest
from pathlib import Path
P=Path(__file__).resolve().parents[2]
R=Path(os.environ.get('AT1_AUDIO_CLOCK_RUNTIME',P/'upstream/runtime/runtime'))
class AudioClock(unittest.TestCase):
 def build(self,source,runtime,extra=()):
  with tempfile.TemporaryDirectory() as tmp:
   exe=Path(tmp)/'test';compiler=shlex.split(os.environ.get('CXX') or shutil.which('g++') or 'c++')
   subprocess.run([*compiler,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-pthread',*extra,
    '-I'+str(runtime/'src'),'-I'+str(runtime/'include'),str(P/'tests/audio'/source),'-o',str(exe)],check=True,timeout=90)
   subprocess.run([str(exe)],check=True,timeout=15)
 def test_scalar_ledger(self):self.build('audio_clock_cpu.cpp',P/'upstream/runtime/runtime',('-fsanitize=undefined','-fno-sanitize-recover=all'))
 def test_actual_spu2(self):self.build('native_audio_clock_spu_cpu.cpp',R)
 def test_staging_and_host_capture(self):
  for name in ('build_windows.py','package_port.py'):
   self.assertIn('runtime/include/ps2/audio_clock.hpp',(P/'tools'/name).read_text())
  main=(P/'upstream/runtime/host/main.cpp').read_text()
  self.assertIn('ps2::audio_clock::configure(true)',main)
  self.assertIn('clock.adma_valid=adma.valid',main)
if __name__=='__main__':unittest.main()

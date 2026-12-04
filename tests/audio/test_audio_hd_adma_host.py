"""Real SDL dummy callback thread plus HD catalog/actual host pipe; no game build."""
from pathlib import Path
import os,struct,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
import sys
sys.path.insert(0, str(ROOT / 'tests'))
class HDHost(unittest.TestCase):
 def test_pcm16_and_pcm24_through_host_callback(self):
  from sdl_host_build import build, RUNTIME
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);exe=folder/'host'
   iop=RUNTIME/'runtime/src/iop'
   build(exe, Path(__file__).with_name('audio_hd_adma_host_cpu.cpp'), RUNTIME/'host/stretch.cpp', iop/'spu2.cpp', iop/'native_lossless_music.cpp', sanitize=True)
   for bits in (16,24):
    samples=[]
    for frame in range(2304):
     if bits==16:pair=[(frame*71)%65536-32768,32767-(frame*43)%65536]
     else:pair=[(frame*65537)%16777216-8388608,8388607-(frame*17171)%16777216]
     samples+=pair
    if bits==24:samples[:8]=[-8388608,8388607,-384,384,-128,128,-129,129]
    raw=b''.join(v.to_bytes(bits//8,'little',signed=True) for v in samples)
    expected=samples if bits==16 else [min(32767,max(-32768,round(v/256))) for v in samples]
    pcm=folder/'expected.bin';pcm.write_bytes(struct.pack('<'+'h'*len(expected),*expected))
    wav=folder/'HD stereo.wav';wav.write_bytes(struct.pack('<4sI4s4sIHHIIHH4sI',b'RIFF',36+len(raw),b'WAVE',b'fmt ',16,1,2,48000,48000*bits//4,bits//4,bits,b'data',len(raw))+raw)
    for lane in ("direct","adma"):
     with self.subTest(bits=bits,lane=lane):
      subprocess.run([str(exe),str(wav),str(pcm),lane],check=True,timeout=15)
if __name__=='__main__':unittest.main()

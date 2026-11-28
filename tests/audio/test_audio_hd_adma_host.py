"""Real SDL dummy callback thread plus HD catalog/actual host pipe; no game build."""
from pathlib import Path
import os,struct,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class HDHost(unittest.TestCase):
 def test_pcm16_and_pcm24_through_host_callback(self):
  include=os.environ.get('AT1_SDL_INCLUDE');library=os.environ.get('AT1_SDL_LIBRARY')
  if not include or not library:self.skipTest('installed SDL2 headers/library required')
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  start=source.index('void queue_audio(const std::int16_t *samples, std::size_t frames) {')
  callback=source.index('\nvoid audio_callback(',start)
  end=source.index('\n}\n',callback)+2
  fragment=source[start:end]
  self.assertEqual(fragment.count('void audio_callback('),1);self.assertEqual(fragment.count('g_pipe->render('),1);self.assertEqual(fragment.count('g_pipe->push('),1)
  harness=(ROOT/'tests/audio/audio_hd_adma_host_cpu.cpp').read_text();self.assertEqual(harness.count('// INSERT_PRODUCTION_CALLBACKS'),1)
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);cpp=folder/'host.cpp';cpp.write_text(harness.replace('// INSERT_PRODUCTION_CALLBACKS',fragment));exe=folder/'host'
   host=ROOT/'upstream/runtime/host';iop=ROOT/'upstream/runtime/runtime/src/iop'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),'-I'+str(iop),'-I'+str(ROOT/'upstream/runtime/runtime/src'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+include,str(cpp),str(host/'stretch.cpp'),str(iop/'native_lossless_music.cpp'),library,'-pthread','-o',str(exe)],check=True,timeout=90)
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

from pathlib import Path
import shutil,struct,subprocess,tempfile,unittest,wave
ROOT=Path(__file__).resolve().parents[2]
class FlacCache(unittest.TestCase):
 @unittest.skipUnless(shutil.which('ffmpeg'),'FFmpeg synthetic FLAC encoder unavailable')
 def test_decoder_cursor_reuse(self):
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);pcm=b''.join(struct.pack('<hh',i*7919%65536-32768,i*10427%65536-32768) for i in range(20033))
   with wave.open(str(folder/'source.wav'),'wb') as f:
    f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000);f.writeframes(pcm)
   subprocess.run(['ffmpeg','-nostdin','-v','error','-i',str(folder/'source.wav'),'-c:a','flac','-frame_size','1024',str(folder/'source.flac')],check=True,timeout=30)
   runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=folder/'cache'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-subobject-linkage','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(runtime),str(ROOT/'tests/audio/native_flac_cache_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe),str(folder/'source.flac')],check=True,timeout=15)
if __name__=='__main__':unittest.main()

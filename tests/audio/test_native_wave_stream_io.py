from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class WaveStreamIo(unittest.TestCase):
 def test_actual_stream_adapter_seek_calls(self):
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'stream'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-subobject-linkage','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/runtime/src/iop'),str(ROOT/'tests/audio/native_wave_stream_io_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe)],check=True,timeout=10)
if __name__=='__main__':unittest.main()

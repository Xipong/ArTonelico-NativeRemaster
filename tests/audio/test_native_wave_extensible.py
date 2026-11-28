from pathlib import Path
import struct,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class WaveExtensible(unittest.TestCase):
 def test_native_format_and_exact_pcm(self):
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);(folder/'reject').mkdir()
   pcm=b''.join(struct.pack('<hh',i*79-20000,20000-i*79) for i in range(267))
   guid=bytes.fromhex('0100000000001000800000aa00389b71')
   fmt=struct.pack('<HHIIHHHHI',0xfffe,2,48000,192000,4,16,22,16,3)+guid
   def write(path,header):
    chunks=b'fmt '+struct.pack('<I',len(header))+header+(b'\0' if len(header)%2 else b'')+b'data'+struct.pack('<I',len(pcm))+pcm
    path.write_bytes(b'RIFF'+struct.pack('<I',len(chunks)+4)+b'WAVE'+chunks)
   write(folder/'valid.wav',fmt)
   extra=bytearray(fmt+b'\0\0');struct.pack_into('<H',extra,16,24);write(folder/'extra.wav',extra)
   for name,offset,value,code in [('float',24,3,'I'),('validbits',18,15,'H'),('container24',14,24,'H'),('mask0',20,0,'I'),('surround',20,0x33,'I'),('center',20,4,'I'),('cbsmall',16,20,'H'),('cboverrun',16,24,'H'),('rate',4,44100,'I'),('mono',2,1,'H')]:
    bad=bytearray(fmt);struct.pack_into('<'+code,bad,offset,value);write(folder/'reject'/f'{name}.wav',bad)
   for n in [16,18,22,24,39]:write(folder/'reject'/f'short{n}.wav',fmt[:n])
   runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=folder/'extensible'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(runtime),str(ROOT/'tests/audio/native_wave_extensible_cpu.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe),str(folder)],check=True,timeout=10)
if __name__=='__main__':unittest.main()

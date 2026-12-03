"""Optional real-disc source-bound ADX parity; never exports media or raw headers."""
from pathlib import Path
import hashlib,json,os,struct,subprocess,sys,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from test_adx_original_coefficients import original_coefficients
from extract_native_audio_modules import ELF_SHA256
from test_native_adx_real_disc import original_stream_member

class RealADXLoop(unittest.TestCase):
 def test_one_real_track_and_saved_history_loop(self):
  required=['AT1_GENERATED','AT1_ELF']
  if any(not os.environ.get(k) for k in required) or not (os.environ.get('AT1_STREAM_AFS') or os.environ.get('AT1_DISC_PAK')):
   self.skipTest('private generated/ELF and installed STREAM.AFS or disc inputs required')
  elf=Path(os.environ['AT1_ELF']);boot=elf.read_bytes();self.assertEqual(hashlib.sha256(boot).hexdigest(),ELF_SHA256)
  source=(Path(os.environ['AT1_GENERATED'])/'unit_00B0.cpp').read_text();start=source.index('L_003C0418:\n');end=source.index('    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));',start);body=source[start:end]
  self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),'aa974f52f226d916d449080ff4caa483b248ba1feffd96b941fdefceaabe711f')
  self.assertEqual(hashlib.sha256(boot[0x3c0418-0xff000:0x3c0674-0xff000]).hexdigest(),'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947')
  coefficients=original_coefficients(os.environ["AT1_GENERATED"],elf);self.assertEqual(coefficients,(7400,-3342))
  data=original_stream_member(boot,85);h=data[:60];self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\x00')
  self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
  header_bytes=int.from_bytes(h[2:4],'big')+4;frames=int.from_bytes(h[12:16],'big')
  self.assertEqual(int.from_bytes(h[34:36],'big'),1)
  start=int.from_bytes(h[40:44],'big');end=int.from_bytes(h[48:52],'big')
  self.assertEqual((frames,start,end),(2425504,114848,2418848));self.assertEqual(frames%32,0)
  self.assertEqual(int.from_bytes(h[44:48],'big'),header_bytes+start//32*36)
  self.assertEqual(int.from_bytes(h[52:56],'big'),header_bytes+end//32*36)
  n=frames//32;self.assertLessEqual(header_bytes+n*36,len(data))
  history=struct.unpack('>hhhh',h[24:32])
  record=' '.join(map(str,[frames,start,end,*history,*coefficients]))+' '+data[header_bytes:header_bytes+n*36].hex()
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);(tmp/'native_adx_real_aot.inc').write_text('namespace original_block {using namespace ps2;void run(Cpu&c){'+body+'L_003C06AC: return;}}\n')
   exe=tmp/'real';subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_adx_real_loop_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-I'+str(ROOT/'upstream/runtime/runtime/src/iop'),str(ROOT/'upstream/runtime/runtime/src/iop/native_lossless_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   result=subprocess.run([str(exe),str(elf),str(tmp/'private-reference.wav')],input=record+'\n',text=True,capture_output=True,check=True,timeout=180)
   report=json.loads(result.stdout);self.assertEqual(report['blocks'],75797);self.assertTrue(report['full_cpu_and_ram_equal']);self.assertTrue(report['saved_history_seam_equal']);self.assertEqual(report['catalog_seam_wraps'],3);self.assertTrue(report['zero_history_changed_seam']);print(json.dumps(report))
if __name__=='__main__':unittest.main()

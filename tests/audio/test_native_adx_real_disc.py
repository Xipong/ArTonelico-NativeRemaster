"""Compare installed ADX prefixes with the retail decoder."""
from pathlib import Path
import hashlib,json,os,struct,subprocess,sys,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from test_adx_original_coefficients import original_coefficients
from at1_iso_root import ELF_SHA256
from retail_tracks import retail_tracks


class RealADX(unittest.TestCase):
 def test_seeded_retail_blocks_against_original(self):
  required=['AT1_GENERATED','AT1_ELF','AT1_INSTALLED_TEST_DATA']
  if any(not os.environ.get(k) for k in required):self.skipTest('generated units, ELF and installed game data required')
  elf=Path(os.environ['AT1_ELF']);boot=elf.read_bytes();self.assertEqual(hashlib.sha256(boot).hexdigest(),ELF_SHA256)
  source=(Path(os.environ['AT1_GENERATED'])/'unit_00B0.cpp').read_text();start=source.index('L_003C0418:\n');end=source.index('    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));',start);body=source[start:end]
  self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),'aa974f52f226d916d449080ff4caa483b248ba1feffd96b941fdefceaabe711f')
  self.assertEqual(hashlib.sha256(boot[0x3c0418-0xff000:0x3c0674-0xff000]).hexdigest(),'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947')
  coefficients=original_coefficients(os.environ["AT1_GENERATED"],elf);self.assertEqual(coefficients,(7400,-3342))
  records=[];nonzero=0
  for member, track in enumerate(retail_tracks(os.environ['AT1_INSTALLED_TEST_DATA'])):
   with track.open('rb') as stream:
    h=stream.read(40);length=track.stat().st_size
    self.assertEqual(h[:2],b'\x80\0');self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\x00')
    self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
    header_bytes=int.from_bytes(h[2:4],'big')+4;frames=int.from_bytes(h[12:16],'big');self.assertGreater(frames,0)
    n=min(256,(frames+31)//32);self.assertLessEqual(header_bytes+n*36,length)
    history=struct.unpack('>hhhh',h[24:32]);nonzero+=bool(any(history))
    # These coefficients are from the pinned original builder and original
    # libcos, not a guessed generic ADX formula or host cosine substitute.
    stream.seek(header_bytes)
    records.append(' '.join(map(str,[member,n,*history,*coefficients]))+' '+stream.read(n*36).hex())
  self.assertEqual(nonzero,13)
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);(tmp/'native_adx_real_aot.inc').write_text('namespace original_block {using namespace ps2;void run(Cpu&c){'+body+'L_003C06AC: return;}}\n')
   exe=tmp/'real';subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_adx_real_disc_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   result=subprocess.run([str(exe),str(elf)],input='\n'.join(records)+'\n',text=True,capture_output=True,check=True,timeout=180)
   report=json.loads(result.stdout);self.assertEqual(report['tracks'],121);self.assertEqual(report['blocks'],121*256);self.assertEqual(report['nonzero_history_tracks'],13);self.assertGreater(report['zero_seed_changed_first_block'],0);print(json.dumps(report))
if __name__=='__main__':unittest.main()

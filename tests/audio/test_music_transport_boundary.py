"""Original transport pump and serializer; cache, DMA and ACK replies are supplied."""
from pathlib import Path
import hashlib,os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
SLICES=[('packet.inc', 'unit_00AD.cpp', 'L_003B7AB0:', 'L_003B7E20:', '17de8b8cd940edea632b1b484b6dd279fa04edff3292675c76e0bae558cfc0ba'), ('registration.inc', 'unit_00AC.cpp', 'L_003B2F30:', 'L_003B2F40:', '81a8e36f28452e5114dc86c742bf21c017277b63f33ec435c34d66a5a60e75fb'), ('pump.inc', 'unit_00AC.cpp', 'L_003B2F40:', 'L_003B30B0:', 'cd00f05fcab93729a1c601a8f1d51a7c01ac2430ab411c1cc66cc38fb8aaa93e')]
class TransportBoundary(unittest.TestCase):
 def test_original_transport_boundary(self):
  if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):self.skipTest('private source/ELF required')
  self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
  with tempfile.TemporaryDirectory() as folder:
   tmp=Path(folder)
   for name,unit,a,b,digest in SLICES:
    text=(Path(os.environ['AT1_GENERATED'])/unit).read_text();self.assertEqual(text.count(a),1);self.assertEqual(text.count(b),1)
    body=text[text.index(a):text.index(b)];self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),digest);(tmp/name).write_text(body)
   exe=tmp/'proof';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_transport_cpu.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90);subprocess.run([str(exe)],check=True,timeout=20)
   path=tmp/'pump.inc';text=path.read_text();anchor='if (c.r[2].d[0] != c.r[4].d[0])';self.assertEqual(text.count(anchor),1);path.write_text(text.replace(anchor,'if (false)'))
   subprocess.run(cmd,check=True,timeout=90);wrong=subprocess.run([str(exe)],capture_output=True,text=True,timeout=20);self.assertNotEqual(wrong.returncode,0);self.assertIn('ld32(Buf)==1&&ld16(Buf+16)==2',wrong.stderr)
if __name__=='__main__':unittest.main()

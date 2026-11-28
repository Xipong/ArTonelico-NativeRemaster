"""Original constructor and serializer; external channel/RPC replies are supplied."""
from pathlib import Path
import hashlib,os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
SLICES=[('constructor.inc', 'unit_00AE.cpp', 'L_003B8608:', 'L_003B89A8:', 'bcaedf991b5f2a30bab4953d80a9ed77826081e8cbe9a1947cc8be9ce779d6d9'), ('packet.inc', 'unit_00AD.cpp', 'L_003B7AB0:', 'L_003B7E20:', '17de8b8cd940edea632b1b484b6dd279fa04edff3292675c76e0bae558cfc0ba')]
class HandlePacket(unittest.TestCase):
 def test_original_handle_packet(self):
  if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):self.skipTest('private source/ELF required')
  self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
  with tempfile.TemporaryDirectory() as folder:
   tmp=Path(folder)
   for name,unit,a,b,digest in SLICES:
    text=(Path(os.environ['AT1_GENERATED'])/unit).read_text();self.assertEqual(text.count(a),1);self.assertEqual(text.count(b),1)
    body=text[text.index(a):text.index(b)];self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),digest);(tmp/name).write_text(body)
   exe=tmp/'proof';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_handle_packet_cpu.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90);subprocess.run([str(exe)],check=True,timeout=20)
   path=tmp/'packet.inc';text=path.read_text();anchor='ld32((c.r[7].w[0] + 32u))';self.assertGreater(text.count(anchor),0);path.write_text(text.replace(anchor,'ld32((c.r[7].w[0] + 24u))'))
   subprocess.run(cmd,check=True,timeout=90);wrong=subprocess.run([str(exe)],capture_output=True,text=True,timeout=20);self.assertNotEqual(wrong.returncode,0);self.assertIn('ld32(Packet+20)==Handle',wrong.stderr)
if __name__=='__main__':unittest.main()

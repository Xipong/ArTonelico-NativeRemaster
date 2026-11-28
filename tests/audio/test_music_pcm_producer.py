"""Original EE pump to actual IRX ACK; cache and checked DMA adapter supplied."""
from pathlib import Path
import hashlib,os,subprocess,tempfile,unittest,sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"tools"))
import prepare_native_audio_irx as prep
ROOT=Path(__file__).resolve().parents[2]
SLICES=[('packet.inc', 'unit_00AD.cpp', 'L_003B7AB0:', 'L_003B7E20:', '17de8b8cd940edea632b1b484b6dd279fa04edff3292675c76e0bae558cfc0ba'), ('registration.inc', 'unit_00AC.cpp', 'L_003B2F30:', 'L_003B2F40:', '81a8e36f28452e5114dc86c742bf21c017277b63f33ec435c34d66a5a60e75fb'), ('pump.inc', 'unit_00AC.cpp', 'L_003B2F40:', 'L_003B30B0:', 'cd00f05fcab93729a1c601a8f1d51a7c01ac2430ab411c1cc66cc38fb8aaa93e')]
SLICES += [('worker.inc', 'unit_00B0.cpp', 'L_003C1080:', 'L_003C1140:', '611f5fd95dcd7e35f2de784b864e737228772613c10c1f23487e7d47346216f1'), ('producer.inc', 'unit_00B0.cpp', 'L_003C0D10:', 'L_003C1078:', 'cca579e7bbb0ec0bad7f6cdc4e6c1d514c5ecfddd2fa81a48c55c48511d9ce12'), ('split.inc', 'unit_00AE.cpp', 'L_003BBAC0:', 'L_003BBB20:', '3a9fc3e24c40e5a9a45876ea7e552dcd4b99a526cb4c27060a5f37f41f51fbfe')]
class PcmProducer(unittest.TestCase):
 def test_original_pcm_producer(self):
  if not all(os.environ.get(k) for k in ('AT1_GENERATED','AT1_ELF','AT1_MODULES_FP')):self.skipTest('private source/ELF required')
  self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
  with tempfile.TemporaryDirectory() as folder:
   tmp=Path(folder)
   for name,unit,a,b,digest in SLICES:
    text=(Path(os.environ['AT1_GENERATED'])/unit).read_text();self.assertEqual(text.count(a),1);self.assertEqual(text.count(b),1)
    body=text[text.index(a):text.index(b)];self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),digest);(tmp/name).write_text(body)
   private=tmp/'private';prep.prepare(Path(os.environ['AT1_MODULES_FP']),private)
   vendor=ROOT/'third_party/bozo_native_irx';sources=[vendor/'runtime'/p for p in ['native/compiled_libraries.cpp','native/host_services.cpp','audio/libsd.cpp','audio/mixer.cpp','audio/port_stream.cpp']]
   exe=tmp/'proof';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(private),'-I'+str(vendor/'include'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),*map(str,sources),str(private/'cri_adxi_iop.cpp'),str(ROOT/'tests/audio/native_music_pcm_producer_cpu.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=180);subprocess.run([str(exe),str(private/'cri_adxi.bin')],check=True,timeout=30)
   wrong=subprocess.run([str(exe),str(private/'cri_adxi.bin'),'--drop-dma'],capture_output=True,text=True,timeout=30);self.assertNotEqual(wrong.returncode,0);self.assertIn('ld32(Ack+60)==2',wrong.stderr)
if __name__=='__main__':unittest.main()

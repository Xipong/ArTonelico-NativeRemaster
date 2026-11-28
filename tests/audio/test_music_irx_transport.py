"""Original EE pump to actual IRX ACK; cache and checked DMA adapter supplied."""
from pathlib import Path
import hashlib,os,subprocess,tempfile,unittest,sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"tools"))
import prepare_native_audio_irx as prep
ROOT=Path(__file__).resolve().parents[2]
SLICES=[('packet.inc', 'unit_00AD.cpp', 'L_003B7AB0:', 'L_003B7E20:', '17de8b8cd940edea632b1b484b6dd279fa04edff3292675c76e0bae558cfc0ba'), ('registration.inc', 'unit_00AC.cpp', 'L_003B2F30:', 'L_003B2F40:', '81a8e36f28452e5114dc86c742bf21c017277b63f33ec435c34d66a5a60e75fb'), ('pump.inc', 'unit_00AC.cpp', 'L_003B2F40:', 'L_003B30B0:', 'cd00f05fcab93729a1c601a8f1d51a7c01ac2430ab411c1cc66cc38fb8aaa93e')]
class IrxTransportBoundary(unittest.TestCase):
 def test_original_irx_transport_boundary(self):
  if not all(os.environ.get(k) for k in ('AT1_GENERATED','AT1_ELF','AT1_MODULES_FP')):self.skipTest('private source/ELF required')
  self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
  with tempfile.TemporaryDirectory() as folder:
   tmp=Path(folder)
   for name,unit,a,b,digest in SLICES:
    text=(Path(os.environ['AT1_GENERATED'])/unit).read_text();self.assertEqual(text.count(a),1);self.assertEqual(text.count(b),1)
    body=text[text.index(a):text.index(b)];self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),digest);(tmp/name).write_text(body)
   private=tmp/'private';prep.prepare(Path(os.environ['AT1_MODULES_FP']),private)
   vendor=ROOT/'third_party/bozo_native_irx';sources=[vendor/'runtime'/p for p in ['native/compiled_libraries.cpp','native/host_services.cpp','audio/libsd.cpp','audio/mixer.cpp','audio/port_stream.cpp']]
   exe=tmp/'proof';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(private),'-I'+str(vendor/'include'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),*map(str,sources),str(private/'cri_adxi_iop.cpp'),str(ROOT/'tests/audio/native_music_irx_transport_cpu.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=180);subprocess.run([str(exe),str(private/'cri_adxi.bin')],check=True,timeout=30)
   wrong=subprocess.run([str(exe),str(private/'cri_adxi.bin'),'--drop-dma'],capture_output=True,text=True,timeout=30);self.assertNotEqual(wrong.returncode,0);self.assertIn('ld32(Ack+60)==2',wrong.stderr)
if __name__=='__main__':unittest.main()

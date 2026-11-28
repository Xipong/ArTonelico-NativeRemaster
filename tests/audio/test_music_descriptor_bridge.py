"""Original EE pump to actual IRX ACK; cache and checked DMA adapter supplied."""
from pathlib import Path
import hashlib,os,subprocess,tempfile,unittest,sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"tools"))
import prepare_native_audio_irx as prep
ROOT=Path(__file__).resolve().parents[2]
SLICES=[('packet.inc', 'unit_00AD.cpp', 'L_003B7AB0:', 'L_003B7E20:', '17de8b8cd940edea632b1b484b6dd279fa04edff3292675c76e0bae558cfc0ba'), ('registration.inc', 'unit_00AC.cpp', 'L_003B2F30:', 'L_003B2F40:', '81a8e36f28452e5114dc86c742bf21c017277b63f33ec435c34d66a5a60e75fb'), ('pump.inc', 'unit_00AC.cpp', 'L_003B2F40:', 'L_003B30B0:', 'cd00f05fcab93729a1c601a8f1d51a7c01ac2430ab411c1cc66cc38fb8aaa93e')]
SLICES += [('worker.inc', 'unit_00B0.cpp', 'L_003C1080:', 'L_003C1140:', '611f5fd95dcd7e35f2de784b864e737228772613c10c1f23487e7d47346216f1'), ('producer.inc', 'unit_00B0.cpp', 'L_003C0D10:', 'L_003C1078:', 'cca579e7bbb0ec0bad7f6cdc4e6c1d514c5ecfddd2fa81a48c55c48511d9ce12'), ('split.inc', 'unit_00AE.cpp', 'L_003BBAC0:', 'L_003BBB20:', '3a9fc3e24c40e5a9a45876ea7e552dcd4b99a526cb4c27060a5f37f41f51fbfe')]
SLICES += [('localqueue.inc', 'unit_00AE.cpp', 'L_003BAE28:', 'L_003BBB20:', '47799a7b9b5902f2a2c5621f0d760da2b55f7f9d946e33e1ac8a9d4adb9adb66'), ('bridge-packet.inc', 'unit_00AF.cpp', 'L_003BC298:', 'L_003BC3A8:', 'caf49413e68c71321ea968f88b4bbb637c92899547148fddc4b8e74588462edd'), ('bridge-response.inc', 'unit_00AF.cpp', 'L_003BC1F8:', 'L_003BC298:', 'd609d5521279a7b6ebf7f86f53af7e78573efe945bf43a7dec353da5316301d6'), ('bridge-create.inc', 'unit_00AF.cpp', 'L_003BC5D0:', 'L_003BC6C8:', '6be05f638f0d99e2a43937411e7275a6e9f91521fea88204fe4a98022ed19fd6')]
class DescriptorBridge(unittest.TestCase):
 def test_original_descriptor_bridge(self):
  if not all(os.environ.get(k) for k in ('AT1_GENERATED','AT1_ELF','AT1_MODULES_FP')):self.skipTest('private source/ELF required')
  self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
  import struct
  elf=Path(os.environ['AT1_ELF']).read_bytes(); phoff=struct.unpack_from('<I',elf,28)[0]; size,count=struct.unpack_from('<HH',elf,42)
  def word(address):
   for i in range(count):
    kind,off,va,_,length,*_=struct.unpack_from('<8I',elf,phoff+i*size)
    if kind==1 and va<=address and address+4<=va+length:return struct.unpack_from('<I',elf,off+address-va)[0]
   self.fail('vtable address unmapped')
  self.assertEqual([word(0x8f7ba0+i) for i in (24,28,32)],[0x3bb368,0x3bb690,0x3bb518])
  with tempfile.TemporaryDirectory() as folder:
   tmp=Path(folder)
   for name,unit,a,b,digest in SLICES:
    text=(Path(os.environ['AT1_GENERATED'])/unit).read_text();self.assertEqual(text.count(a),1);self.assertEqual(text.count(b),1)
    body=text[text.index(a):text.index(b)];self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),digest);(tmp/name).write_text(body)
   source=(Path(os.environ['AT1_GENERATED'])/'unit_00AE.cpp').read_text()
   import re
   cases=[(int(e),a) for e,a in re.findall(r'case (\d+)u: goto L_([0-9A-F]+);',source) if 0x3bae28<=int(a,16)<0x3bbb20]
   self.assertEqual(cases,[(262, '003BAE28'), (263, '003BAE4C'), (264, '003BAE5C'), (265, '003BAE64'), (266, '003BAE80'), (267, '003BAEB8'), (268, '003BAF50'), (269, '003BAF68'), (270, '003BAF7C'), (271, '003BAF84'), (272, '003BAF98'), (273, '003BB008'), (274, '003BB020'), (275, '003BB034'), (276, '003BB03C'), (277, '003BB044'), (278, '003BB058'), (279, '003BB09C'), (280, '003BB0B0'), (281, '003BB0D4'), (282, '003BB0E4'), (283, '003BB100'), (284, '003BB160'), (285, '003BB174'), (286, '003BB17C'), (287, '003BB190'), (288, '003BB1F8'), (289, '003BB240'), (290, '003BB268'), (291, '003BB284'), (292, '003BB290'), (293, '003BB298'), (294, '003BB2B0'), (295, '003BB2F4'), (296, '003BB320'), (297, '003BB338'), (298, '003BB368'), (299, '003BB394'), (300, '003BB3A8'), (301, '003BB3C8'), (302, '003BB3F8'), (303, '003BB420'), (304, '003BB448'), (305, '003BB4D4'), (306, '003BB518'), (307, '003BB53C'), (308, '003BB54C'), (309, '003BB568'), (310, '003BB5EC'), (311, '003BB660'), (312, '003BB690'), (313, '003BB6B4'), (314, '003BB6C4'), (315, '003BB6E0'), (316, '003BB7BC'), (317, '003BB800'), (318, '003BB82C'), (319, '003BB840'), (320, '003BB848'), (321, '003BB868'), (322, '003BB8AC'), (323, '003BB8D8'), (324, '003BB930'), (325, '003BB94C'), (326, '003BB958'), (327, '003BB960'), (328, '003BB978'), (329, '003BB9BC'), (330, '003BB9D8'), (331, '003BBA08'), (332, '003BBA1C'), (333, '003BBA24'), (334, '003BBA2C'), (335, '003BBA40'), (336, '003BBA84'), (337, '003BBA98'), (338, '003BBAC0')])
   (tmp/'queue-dispatch.inc').write_text('\n'.join(f'case {e}:goto L_{a};' for e,a in cases))
   private=tmp/'private';prep.prepare(Path(os.environ['AT1_MODULES_FP']),private)
   vendor=ROOT/'third_party/bozo_native_irx';sources=[vendor/'runtime'/p for p in ['native/compiled_libraries.cpp','native/host_services.cpp','audio/libsd.cpp','audio/mixer.cpp','audio/port_stream.cpp']]
   exe=tmp/'proof';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(private),'-I'+str(vendor/'include'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),*map(str,sources),str(private/'cri_adxi_iop.cpp'),str(ROOT/'tests/audio/native_music_descriptor_bridge_cpu.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=180);subprocess.run([str(exe),str(private/'cri_adxi.bin')],check=True,timeout=30)
   wrong=subprocess.run([str(exe),str(private/'cri_adxi.bin'),'--drop-dma'],capture_output=True,text=True,timeout=30);self.assertNotEqual(wrong.returncode,0);self.assertIn('ld32(Ack+60)==2',wrong.stderr)
if __name__=='__main__':unittest.main()

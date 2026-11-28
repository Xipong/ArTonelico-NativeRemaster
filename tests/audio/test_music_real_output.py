"""Original EE pump to actual IRX ACK; cache and checked DMA adapter supplied."""
from pathlib import Path
import hashlib,os,shutil,subprocess,tempfile,unittest,sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"tools"))
import prepare_native_audio_irx as prep
ROOT=Path(__file__).resolve().parents[2]
SLICES=[('packet.inc', 'unit_00AD.cpp', 'L_003B7AB0:', 'L_003B7E20:', '17de8b8cd940edea632b1b484b6dd279fa04edff3292675c76e0bae558cfc0ba'), ('registration.inc', 'unit_00AC.cpp', 'L_003B2F30:', 'L_003B2F40:', '81a8e36f28452e5114dc86c742bf21c017277b63f33ec435c34d66a5a60e75fb'), ('pump.inc', 'unit_00AC.cpp', 'L_003B2F40:', 'L_003B30B0:', 'cd00f05fcab93729a1c601a8f1d51a7c01ac2430ab411c1cc66cc38fb8aaa93e')]
SLICES += [('worker.inc', 'unit_00B0.cpp', 'L_003C1080:', 'L_003C1140:', '611f5fd95dcd7e35f2de784b864e737228772613c10c1f23487e7d47346216f1'), ('producer.inc', 'unit_00B0.cpp', 'L_003C0D10:', 'L_003C1078:', 'cca579e7bbb0ec0bad7f6cdc4e6c1d514c5ecfddd2fa81a48c55c48511d9ce12'), ('split.inc', 'unit_00AE.cpp', 'L_003BBAC0:', 'L_003BBB20:', '3a9fc3e24c40e5a9a45876ea7e552dcd4b99a526cb4c27060a5f37f41f51fbfe')]
SLICES += [('localqueue.inc', 'unit_00AE.cpp', 'L_003BAE28:', 'L_003BBB20:', '47799a7b9b5902f2a2c5621f0d760da2b55f7f9d946e33e1ac8a9d4adb9adb66'), ('bridge-packet.inc', 'unit_00AF.cpp', 'L_003BC298:', 'L_003BC3A8:', 'caf49413e68c71321ea968f88b4bbb637c92899547148fddc4b8e74588462edd'), ('bridge-response.inc', 'unit_00AF.cpp', 'L_003BC1F8:', 'L_003BC298:', 'd609d5521279a7b6ebf7f86f53af7e78573efe945bf43a7dec353da5316301d6'), ('bridge-create.inc', 'unit_00AF.cpp', 'L_003BC5D0:', 'L_003BC6C8:', '6be05f638f0d99e2a43937411e7275a6e9f91521fea88204fe4a98022ed19fd6')]
SLICES += [('circular.inc', 'unit_00AE.cpp', 'L_003BA220:', 'L_003BACE0:', '60cdc1adaf0536fadf80b6d44e382df0cfdca04a89e24b479f813844116113a8'), ('publish.inc', 'unit_00A8.cpp', 'L_003A1BB0:', 'L_003A1D78:', 'ee525f52e189e8685027baf4e4cb62095aef648e03caf8644fdb5ce8917ed130'), ('sample-total.inc', 'unit_00A6.cpp', 'L_00398D08:', 'L_00398D20:', '912f6c4ed80b9825985d017f5ceb88936e20fd7d6c2231c2b59bbc5f943fab0e'), ('job-geometry.inc', 'unit_00A6.cpp', 'L_00399108:', 'L_00399118:', '0bcfd15bbc14b8904b8db1f1200688192f6b54378b87f58386ab5fbbdb35b1d5'), ('job-ack.inc', 'unit_00A6.cpp', 'L_003990C8:', 'L_00399108:', '3147e34e7cddbbc90e49f7abd4dd515399e5b059c663838fe39549e6aa38a06d'), ('channels.inc', 'unit_00A6.cpp', 'L_00398C60:', 'L_00398C90:', '56cab3b9aff994ef4fe7ed99954897c70bb55f4f69bff1d0a5777bcd7b6c3e77'), ('job-release.inc', 'unit_00AB.cpp', 'L_003AC150:', 'L_003AC168:', '68544c0a9626698e7c879df28cc7585cdcb0c2e3df3681a5c7edcdc21aa8429d')]
SLICES += [('scheduler.inc', 'unit_00AB.cpp', 'L_003AC170:', 'L_003AC2E8:', '416c34fd13840f2e8bda1252e15f358726bc6b9900e1fcbea68ac20cbd292ac4'), ('decode.inc', 'unit_00B0.cpp', 'L_003C0390:', 'L_003C0748:', '91f0ec674c18c713ee239de931108250728eabe74cc8aa06f49c4e2cd73fcd4d')]
def decode_prefix(data, history, coefficients):
 samples=[[],[]];states=[history[:2],history[2:]]
 for block in range(64):
  for ch in range(2):
   chunk=data[block*36+ch*18:block*36+ch*18+18]
   scale=(int.from_bytes(chunk[:2],'big')&8191)+1
   h1,h2=states[ch]
   for byte in chunk[2:]:
    for nibble in (byte>>4,byte&15):
     v=(nibble if nibble<8 else nibble-16)*scale+(coefficients[0]*h1+coefficients[1]*h2)//4096
     v=max(-32768,min(32767,v));samples[ch].append(v);h2,h1=h1,v
   states[ch]=[h1,h2]
 return [v for pair in zip(*samples) for v in pair]

def authored_prefix(coefficients):
 import struct
 history=(16384,-8192,-10500,7500)
 data=b''.join((199+block*5+ch*557).to_bytes(2,'big')+
               bytes((i*17+block*13+ch*67+5)&255 for i in range(16))
               for block in range(64) for ch in range(2))
 return struct.pack('<6hI',*history,*coefficients,2048)+data+struct.pack('<4096h',*decode_prefix(data,history,coefficients))

class RealOutput(unittest.TestCase):
 @unittest.skipUnless(shutil.which(os.environ.get('CXX','g++')),'C++20 compiler unavailable')
 def test_handoff_uses_real_session_api(self):
  with tempfile.TemporaryDirectory() as folder:
   source=Path(folder)/'signature.cpp'
   source.write_text(r"""
#include "native_cri_real_cue_handoff.hpp"
void verify(bozo::native::irx::Image image, std::span<std::uint8_t> ram,
            std::span<const std::int16_t> reference) {
    cue_handoff::ReadyPair ready{};
    cue_handoff::QueueOwner owner{};
    cue_handoff::qualify([&]{return image;},ram,ready,owner,reference,[]{});
}
""")
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-Wall','-Wextra','-Werror','-fsyntax-only',
                   '-I'+str(ROOT/'tests'),'-I'+str(ROOT/'upstream/runtime/runtime/src/iop'),
                   '-I'+str(ROOT/'third_party/bozo_native_irx/include'),str(source)],
                  check=True,timeout=30)
 @unittest.skipUnless(shutil.which(os.environ.get('CXX','g++')),'C++20 compiler unavailable')
 def test_ready_pair_transfer_refusal_and_reset(self):
  with tempfile.TemporaryDirectory() as folder:
   binary=Path(folder)/'ready-pair'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-Wall','-Wextra','-Werror',
                   '-fsanitize=undefined','-fno-sanitize-recover=all',
                   '-I'+str(ROOT/'upstream/runtime/runtime/src/iop'),
                   '-I'+str(ROOT/'third_party/bozo_native_irx/include'),
                   str(ROOT/'tests/audio/native_cri_ready_pair_cpu.cpp'),'-o',str(binary)],
                  check=True,timeout=30)
   subprocess.run([str(binary)],check=True,timeout=10)
 def test_real_output(self):
  if not os.environ.get('AT1_DISC_PAK'):self.skipTest('private retail source disc required')
  self.check_output(with_disc=True)
 def test_authored_adx_with_real_aot_and_irx(self):
  self.check_output(with_disc=False)
 def check_output(self, with_disc):
  if not all(os.environ.get(k) for k in ('AT1_GENERATED','AT1_ELF','AT1_MODULES_FP')):
   self.skipTest('private generated source, ELF and IRX pack required')
  self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
  import struct
  elf=Path(os.environ['AT1_ELF']).read_bytes(); phoff=struct.unpack_from('<I',elf,28)[0]; size,count=struct.unpack_from('<HH',elf,42)
  def word(address):
   for i in range(count):
    kind,off,va,_,length,*_=struct.unpack_from('<8I',elf,phoff+i*size)
    if kind==1 and va<=address and address+4<=va+length:return struct.unpack_from('<I',elf,off+address-va)[0]
   self.fail('vtable address unmapped')
  self.assertEqual([word(0x8f7ba0+i) for i in (24,28,32)],[0x3bb368,0x3bb690,0x3bb518])
  self.assertEqual([word(0x8f3b68+i) for i in (24,28,32,36)],[0x3ba518,0x3ba8e8,0x3ba718,0x3ba4c8])
  with tempfile.TemporaryDirectory() as folder:
   tmp=Path(folder)
   for name,unit,a,b,digest in SLICES:
    text=(Path(os.environ['AT1_GENERATED'])/unit).read_text();self.assertEqual(text.count(a),1);self.assertEqual(text.count(b),1)
    body=text[text.index(a):text.index(b)];self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),digest);(tmp/name).write_text(body)
   source=(Path(os.environ['AT1_GENERATED'])/'unit_00AE.cpp').read_text()
   import re
   cases=[(int(e),a) for e,a in re.findall(r'case (\d+)u: goto L_([0-9A-F]+);',source) if 0x3bae28<=int(a,16)<0x3bbb20 or 0x3ba220<=int(a,16)<0x3bace0]
   self.assertEqual(cases,[(196, '003BA220'), (197, '003BA244'), (198, '003BA254'), (199, '003BA25C'), (200, '003BA278'), (201, '003BA2B0'), (202, '003BA330'), (203, '003BA348'), (204, '003BA35C'), (205, '003BA364'), (206, '003BA378'), (207, '003BA3E8'), (208, '003BA400'), (209, '003BA408'), (210, '003BA418'), (211, '003BA42C'), (212, '003BA434'), (213, '003BA448'), (214, '003BA4C8'), (215, '003BA504'), (216, '003BA518'), (217, '003BA544'), (218, '003BA558'), (219, '003BA578'), (220, '003BA708'), (221, '003BA718'), (222, '003BA73C'), (223, '003BA74C'), (224, '003BA768'), (225, '003BA82C'), (226, '003BA86C'), (227, '003BA8D0'), (228, '003BA8E8'), (229, '003BA90C'), (230, '003BA91C'), (231, '003BA938'), (232, '003BAA54'), (233, '003BAAD4'), (234, '003BAB00'), (235, '003BAB18'), (236, '003BAB44'), (237, '003BAB58'), (238, '003BAB60'), (239, '003BAB80'), (240, '003BABDC'), (241, '003BAC54'), (242, '003BAC78'), (243, '003BAC80'), (244, '003BAC88'), (245, '003BACA8'), (246, '003BACC0'), (262, '003BAE28'), (263, '003BAE4C'), (264, '003BAE5C'), (265, '003BAE64'), (266, '003BAE80'), (267, '003BAEB8'), (268, '003BAF50'), (269, '003BAF68'), (270, '003BAF7C'), (271, '003BAF84'), (272, '003BAF98'), (273, '003BB008'), (274, '003BB020'), (275, '003BB034'), (276, '003BB03C'), (277, '003BB044'), (278, '003BB058'), (279, '003BB09C'), (280, '003BB0B0'), (281, '003BB0D4'), (282, '003BB0E4'), (283, '003BB100'), (284, '003BB160'), (285, '003BB174'), (286, '003BB17C'), (287, '003BB190'), (288, '003BB1F8'), (289, '003BB240'), (290, '003BB268'), (291, '003BB284'), (292, '003BB290'), (293, '003BB298'), (294, '003BB2B0'), (295, '003BB2F4'), (296, '003BB320'), (297, '003BB338'), (298, '003BB368'), (299, '003BB394'), (300, '003BB3A8'), (301, '003BB3C8'), (302, '003BB3F8'), (303, '003BB420'), (304, '003BB448'), (305, '003BB4D4'), (306, '003BB518'), (307, '003BB53C'), (308, '003BB54C'), (309, '003BB568'), (310, '003BB5EC'), (311, '003BB660'), (312, '003BB690'), (313, '003BB6B4'), (314, '003BB6C4'), (315, '003BB6E0'), (316, '003BB7BC'), (317, '003BB800'), (318, '003BB82C'), (319, '003BB840'), (320, '003BB848'), (321, '003BB868'), (322, '003BB8AC'), (323, '003BB8D8'), (324, '003BB930'), (325, '003BB94C'), (326, '003BB958'), (327, '003BB960'), (328, '003BB978'), (329, '003BB9BC'), (330, '003BB9D8'), (331, '003BBA08'), (332, '003BBA1C'), (333, '003BBA24'), (334, '003BBA2C'), (335, '003BBA40'), (336, '003BBA84'), (337, '003BBA98'), (338, '003BBAC0')])
   (tmp/'queue-dispatch.inc').write_text('\n'.join(f'case {e}:goto L_{a};' for e,a in cases))
   from test_adx_original_coefficients import original_coefficients
   coefficients=original_coefficients(Path(os.environ['AT1_GENERATED']),Path(os.environ['AT1_ELF']));self.assertEqual(coefficients,(7400,-3342))
   if with_disc:
    from test_native_adx_real_disc import subdirectory
    from extract_native_audio_modules import PakReader,root_files,ISO_BYTES,ISO_SHA256
    reader=PakReader(Path(os.environ['AT1_DISC_PAK']));chosen=None
    try:
     self.assertEqual((reader.logical_bytes,reader.source_sha256),(ISO_BYTES,ISO_SHA256));files=root_files(reader);base,size,isdir=subdirectory(reader,subdirectory(reader,files['SOUND'])['STREAM'])['STREAM.AFS'];self.assertFalse(isdir);self.assertEqual(reader.read(base,8),b'AFS\0'+struct.pack('<I',121))
     for member,(offset,length) in enumerate(struct.iter_unpack('<II',reader.read(base+8,121*8))):
      self.assertLessEqual(offset+length,size);h=reader.read(base+offset,40);history=list(struct.unpack('>hhhh',h[24:32]))
      if not any(history):continue
      self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\0');self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
      n=int.from_bytes(h[2:4],'big')+4;self.assertGreaterEqual(int.from_bytes(h[12:16],'big'),2048);self.assertLessEqual(n+2304,length);data=reader.read(base+offset+n,2304);interleaved=decode_prefix(data,history,coefficients)
      if not any(interleaved[:2]) or not any(interleaved[-2:]) or interleaved[::2]==interleaved[1::2]:continue
      chosen=member;payload=struct.pack('<6hI',*history,*coefficients,int.from_bytes(h[12:16],'big'))+data+struct.pack('<4096h',*interleaved);break
    finally:reader.close()
    self.assertIsNotNone(chosen);(tmp/'prefix.private').write_bytes(payload);print('real member',chosen,'nonzero history, 2048 frames')
   else:
    (tmp/'prefix.private').write_bytes(authored_prefix(coefficients))
   private=tmp/'private';prep.prepare(Path(os.environ['AT1_MODULES_FP']),private)
   vendor=ROOT/'third_party/bozo_native_irx';sources=[vendor/'runtime'/p for p in ['native/compiled_libraries.cpp','native/host_services.cpp','audio/libsd.cpp','audio/mixer.cpp','audio/port_stream.cpp']]
   runtime=ROOT/'upstream/runtime/runtime/src/iop'
   sources += [runtime/'native_cri_session.cpp']
   exe=tmp/'proof';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(private),'-I'+str(vendor/'include'),'-I'+str(runtime),'-I'+str(ROOT/'upstream/runtime/runtime/include'),*map(str,sources),str(private/'cri_adxi_iop.cpp'),str(ROOT/'tests/audio/native_music_real_output_cpu.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=180);subprocess.run([str(exe),str(private/'cri_adxi.bin'),os.environ['AT1_ELF'],str(tmp/'prefix.private')],check=True,timeout=30)
   handoff=[str(exe),str(private/'cri_adxi.bin'),os.environ['AT1_ELF'],str(tmp/'prefix.private')]
   subprocess.run(handoff+['--native-session-handoff'],check=True,timeout=30)
   subprocess.run(handoff+['--shared-host-cues'],check=True,timeout=30)
   misrouted=subprocess.run(handoff+['--shared-host-wrong-pause'],capture_output=True,text=True,timeout=30)
   self.assertNotEqual(misrouted.returncode,0);self.assertIn('==paused_bytes',misrouted.stderr)
   swapped=subprocess.run(handoff+['--native-session-swap'],capture_output=True,text=True,timeout=30)
   self.assertNotEqual(swapped.returncode,0);self.assertIn('matched!=captured.end()',swapped.stderr)
   wrong=subprocess.run([str(exe),str(private/'cri_adxi.bin'),os.environ['AT1_ELF'],str(tmp/'prefix.private'),'--drop-dma'],capture_output=True,text=True,timeout=30);self.assertNotEqual(wrong.returncode,0);self.assertIn('ld32(Ack+60)==2',wrong.stderr)
   skipped=subprocess.run([str(exe),str(private/'cri_adxi.bin'),os.environ['AT1_ELF'],str(tmp/'prefix.private'),'--skip-publication'],capture_output=True,text=True,timeout=30);self.assertNotEqual(skipped.returncode,0);self.assertIn('QT+52',skipped.stderr)
   zero=subprocess.run([str(exe),str(private/'cri_adxi.bin'),os.environ['AT1_ELF'],str(tmp/'prefix.private'),'--zero-history'],capture_output=True,text=True,timeout=30);self.assertNotEqual(zero.returncode,0);self.assertIn('reference',zero.stderr)
if __name__=='__main__':unittest.main()

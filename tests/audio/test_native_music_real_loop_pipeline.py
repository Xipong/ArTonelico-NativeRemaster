"""Optional real-disc source-bound ADX parity; never exports media or raw headers."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib,json,os,struct,subprocess,sys,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from test_adx_original_coefficients import original_coefficients
import test_native_music_game_aot as finite
import test_native_music_game_loop_aot as game
import test_native_music_loop_aot as loops
from adx_original_history import extract_history
import music_pack_source_index as music_source
from extract_native_audio_modules import PakReader,root_files,ELF_SHA256,ISO_BYTES,ISO_SHA256,SECTOR

def subdirectory(reader,extent):
 at,size,isdir=extent
 if not isdir or not 34<=size<=16<<20:raise ValueError('directory bounds')
 data=reader.read(at,size);items={};pos=0
 while pos<len(data):
  n=data[pos]
  if not n:pos=(pos//SECTOR+1)*SECTOR;continue
  if n<34 or pos+n>len(data):raise ValueError('record bounds')
  row=data[pos:pos+n];ln=row[32]
  if 33+ln>n or row[25]&128:raise ValueError('record type')
  name=row[33:33+ln].split(b';')[0]
  if name not in (b'\0',b'\1'):
   name=name.decode('ascii').upper();off=struct.unpack_from('<I',row,2)[0]*SECTOR;length=struct.unpack_from('<I',row,10)[0]
   if name in items or off>reader.logical_bytes or length>reader.logical_bytes-off:raise ValueError('member bounds')
   items[name]=(off,length,bool(row[25]&2))
  pos+=n
 return items

class RealPipeline(unittest.TestCase):
 def test_real_pcm_through_original_controller(self):
  required=['AT1_GENERATED','AT1_ELF','AT1_DISC_PAK']
  if any(not os.environ.get(k) for k in required):self.skipTest('private generated/ELF/disc inputs required')
  elf=Path(os.environ['AT1_ELF']);boot=elf.read_bytes();self.assertEqual(hashlib.sha256(boot).hexdigest(),ELF_SHA256)
  source=(Path(os.environ['AT1_GENERATED'])/'unit_00B0.cpp').read_text();start=source.index('L_003C0418:\n');end=source.index('    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));',start);body=source[start:end]
  self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),'aa974f52f226d916d449080ff4caa483b248ba1feffd96b941fdefceaabe711f')
  self.assertEqual(hashlib.sha256(boot[0x3c0418-0xff000:0x3c0674-0xff000]).hexdigest(),'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947')
  coefficients=original_coefficients(os.environ["AT1_GENERATED"],elf);self.assertEqual(coefficients,(7400,-3342))
  reader=PakReader(Path(os.environ['AT1_DISC_PAK']));records=[];nonzero=0
  try:
   self.assertEqual((reader.logical_bytes,reader.source_sha256),(ISO_BYTES,ISO_SHA256))
   files=root_files(reader);offset,size,isdir=files['SLPS_256.04'];self.assertFalse(isdir);self.assertEqual(size,len(boot));self.assertEqual(reader.read(offset,size),boot)
   sound=subdirectory(reader,files['SOUND']);stream=subdirectory(reader,sound['STREAM']);base,size,isdir=stream['STREAM.AFS'];self.assertFalse(isdir)
   header=reader.read(base,8);self.assertEqual(header[:4],b'AFS\0');count=struct.unpack_from('<I',header,4)[0];self.assertEqual(count,121)
   self.assertLessEqual(8+count*8,size)
   member=85;offset,length=struct.unpack('<II',reader.read(base+8+member*8,8))
   self.assertLessEqual(offset,size);self.assertLessEqual(length,size-offset)
   h=reader.read(base+offset,60);self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\x00')
   self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
   header_bytes=int.from_bytes(h[2:4],'big')+4;frames=int.from_bytes(h[12:16],'big')
   self.assertEqual(int.from_bytes(h[34:36],'big'),1)
   start=int.from_bytes(h[40:44],'big');end=int.from_bytes(h[48:52],'big')
   self.assertEqual((frames,start,end),(2425504,114848,2418848));self.assertEqual(frames%32,0)
   self.assertEqual(int.from_bytes(h[44:48],'big'),header_bytes+start//32*36)
   self.assertEqual(int.from_bytes(h[52:56],'big'),header_bytes+end//32*36)
   n=frames//32;self.assertLessEqual(header_bytes+n*36,length)
   raw_header=reader.read(base+offset,header_bytes)
   history=struct.unpack('>hhhh',h[24:32])
   records.append(' '.join(map(str,[frames,start,end,*history,*coefficients]))+' '+reader.read(base+offset+header_bytes,n*36).hex())
  finally:reader.close()
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);(tmp/'native_adx_real_aot.inc').write_text('namespace original_block {using namespace ps2;void run(Cpu&c){'+body+'L_003C06AC: return;}}\n')
   exe=tmp/'real';subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_adx_real_loop_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-I'+str(ROOT/'upstream/runtime/runtime/src/iop'),str(ROOT/'upstream/runtime/runtime/src/iop/native_lossless_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   result=subprocess.run([str(exe),str(elf),str(tmp/'wm_orika02.wav')],input='\n'.join(records)+'\n',text=True,capture_output=True,check=True,timeout=180)
   report=json.loads(result.stdout);self.assertEqual(report['blocks'],75797);self.assertTrue(report['full_cpu_and_ram_equal']);self.assertTrue(report['saved_history_seam_equal']);self.assertEqual(report['catalog_seam_wraps'],3);print(json.dumps(report))
   # Continue in the same private temporary directory; never retain reference PCM.
   raw=Path(os.environ['AT1_GENERATED']);original=finite.RANGES
   try:
    finite.RANGES=original+game.EXTRA;finite.extract(raw,elf,tmp/'completion.inc')
   finally:finite.RANGES=original
   loops.extract(raw,elf,tmp/'loops.inc');extract_history(raw,elf,tmp/'original_history.inc')
   text=(tmp/'completion.inc').read_text().replace('goto L_003A1C78;','throw std::runtime_error("unexpected queue publication branch");')
   text=text.replace('L_003A1D44:\n','L_003A1D44:\n proof::observe_loop(c,0x3a1d44);\n')
   (tmp/'native_music_game_loop_aot.inc').write_text(text+(tmp/'loops.inc').read_text().replace('using namespace proof;', 'using namespace proof;using proof::ld8;using proof::ld16;using proof::ld32;using proof::ld64;using proof::st8;using proof::st16;using proof::st32;using proof::st64;'))
   base=(ROOT/'tests/audio/native_music_game_source_cpu.cpp').read_text().replace('r.member==17','r.member==85').replace('.w[0]=17;','.w[0]=85;')
   (tmp/'native_music_game_source_cpu.cpp').write_text(base)
   fixture=(ROOT/'tests/audio/native_music_game_loop_aot_cpu.cpp').read_text()
   fixture=fixture.replace('#include "native_music_game_loop_aot.inc"','#include "native_music_game_loop_aot.inc"\n#include "original_history.inc"')
   a=fixture.index(' case 298:');b=fixture.index(' default:',a)
   fixture=fixture[:a]+' case 298:++snapshots;history_original::unit_00A8(c,entry,0);return;\n case 299:++restores;history_original::unit_00A8(c,entry,0);return;\n'+fixture[b:]
   old='std::int16_t sample(unsigned frame,bool right){return static_cast<std::int16_t>(right?32767-((frame*7919u)%65536u):((frame*7919u)%65536u)-32768);}'
   new='std::vector<std::int16_t> real_pcm;std::int16_t sample(unsigned frame,bool right){return real_pcm.at(frame*2+unsigned(right));}'
   self.assertIn(old,fixture);fixture=fixture.replace(old,new)
   fixture='#include <fstream>\n'+fixture
   fixture=fixture.replace('const unsigned total=start+length,header=64;',f'const unsigned total=start+length,header={header_bytes};')
   fixture=fixture.replace('  Context context;setup(context,header,version,false,total);',f'  Context context;setup(context,header,version,false,{frames});')
   marker='  original_music_fixture::configure(retail_sha256,manifest);'
   fixture=fixture.replace(marker,marker+'\n  {std::ifstream h(std::filesystem::path(manifest).parent_path()/"private-header.bin",std::ios::binary);h.read((char*)g_ram+HEAD,header);assert(unsigned(h.gcount())==header);}')
   fixture=fixture.replace('st16(D+36,1);',f'st16(D+36,1);st16(D+38,{int.from_bytes(raw_header[38:40],"big")});w(D+32,{int.from_bytes(raw_header[32:34],"big",signed=True)});')
   fixture=fixture.replace('.w[0]=17;','.w[0]=85;')
   marker=' std::vector<std::uint8_t> reference(kRamSize);Cpu reference_cpu{};'
   fixture=fixture.replace(marker,marker+f'\n {{std::ifstream w(std::filesystem::path(manifest).parent_path()/"wm_orika02.wav",std::ios::binary);w.seekg(44);real_pcm.resize({frames}*2);w.read((char*)real_pcm.data(),real_pcm.size()*2);assert(std::size_t(w.gcount())==real_pcm.size()*2);}}')
   fixture=fixture.replace('st16(L+(position+i)*2,777);st16(R+(position+i)*2,888);','st16(L+(position+i)*2,sample(begin+offset+i,false));st16(R+(position+i)*2,sample(begin+offset+i,true));')
   fixture=fixture.replace('==777','==sample(begin+offset+i,false)').replace('==888','==sample(begin+offset+i,true)')
   marker='   if(segment==0)original_intro::run(c);else original_repeat::run(c);'
   fixture=fixture.replace(marker,'   const unsigned tail=segment?total:start;st16(J+40,sample(tail-1,false));st16(J+44,sample(tail-2,false));st16(J+42,sample(tail-1,true));st16(J+46,sample(tail-2,true));\n'+marker+'\n   assert(proof::ld16(J+40)==std::uint16_t(sample(start-1,false))&&proof::ld16(J+44)==std::uint16_t(sample(start-2,false))&&proof::ld16(J+42)==std::uint16_t(sample(start-1,true))&&proof::ld16(J+46)==std::uint16_t(sample(start-2,true)));')
   fixture=fixture.replace('assert(!std::memcmp(g_ram,reference.data(),L));assert(!std::memcmp(g_ram+R+8192,reference.data()+R+8192,kRamSize-R-8192));','assert(!std::memcmp(g_ram,reference.data(),kRamSize));')
   cpp=tmp/'pipeline.cpp';cpp.write_text(fixture);exe=tmp/'pipeline';runtime=ROOT/'upstream/runtime/runtime/src/iop'
   cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'tests'),'-I'+str(ROOT/'tests/audio'),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(runtime),str(cpp),str(ROOT/'native/at1_native_music.cpp'),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90)
   (tmp/'private-header.bin').write_bytes(raw_header)
   manifest=tmp/'manifest.txt'
   source=music_source.source_index(os.environ['AT1_DISC_PAK'])
   manifest.write_text(music_source.named_pack(source,tmp))
   subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4'],check=True,timeout=180)
   manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 85 "wm_orika02.wav" {start} {end} - -\n')
   for fault in [0,6,8,9,10]:
    subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4',str(fault)],check=True,timeout=180)

   # Valid files with wrong explicit identity or loop points must never admit.
   for key,point in [(84,start),(85,start+32)]:
    manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 {key} "wm_orika02.wav" {point} {end} - -\n')
    subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4','7'],check=True,timeout=30)

if __name__=='__main__':unittest.main()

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

def checked_replace(text,old,new,count=1):
 if text.count(old)!=count:raise ValueError(f'fixture anchor drift: expected {count} occurrences of {old!r}')
 return text.replace(old,new)

class RealEndPipeline(unittest.TestCase):
 def test_real_partial_loop_end_original_contract(self):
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
   member=17;offset,length=struct.unpack('<II',reader.read(base+8+member*8,8))
   self.assertLessEqual(offset,size);self.assertLessEqual(length,size-offset)
   h=reader.read(base+offset,60);self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\x00')
   self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
   header_bytes=int.from_bytes(h[2:4],'big')+4;frames=int.from_bytes(h[12:16],'big')
   self.assertEqual(int.from_bytes(h[34:36],'big'),1)
   start=int.from_bytes(h[40:44],'big');end=int.from_bytes(h[48:52],'big')
   self.assertEqual((frames,start,end),(913432,169792,897368));self.assertEqual(frames%32,24)
   self.assertEqual(int.from_bytes(h[44:48],'big'),header_bytes+start//32*36)
   self.assertEqual(int.from_bytes(h[52:56],'big'),header_bytes+(end+31)//32*36)
   n=(frames+31)//32;self.assertLessEqual(header_bytes+n*36,length)
   raw_header=reader.read(base+offset,header_bytes)
   history=struct.unpack('>hhhh',h[24:32])
   records.append(' '.join(map(str,[frames,start,end,*history,*coefficients]))+' '+reader.read(base+offset+header_bytes,n*36).hex())
  finally:reader.close()
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);(tmp/'native_adx_real_aot.inc').write_text('namespace original_block {using namespace ps2;void run(Cpu&c){'+body+'L_003C06AC: return;}}\n')
   exe=tmp/'real';subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_adx_real_end_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-I'+str(ROOT/'upstream/runtime/runtime/src/iop'),str(ROOT/'upstream/runtime/runtime/src/iop/native_lossless_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   result=subprocess.run([str(exe),str(elf),str(tmp/'private-reference.wav')],input='\n'.join(records)+'\n',text=True,capture_output=True,check=True,timeout=180)
   report=json.loads(result.stdout);self.assertEqual(report['blocks'],28545);self.assertTrue(report['full_cpu_and_ram_equal']);self.assertTrue(report['saved_history_seam_equal']);self.assertEqual(report['catalog_seam_wraps'],3);print(json.dumps(report))
   # Continue in the same private temporary directory; never retain reference PCM.
   raw=Path(os.environ['AT1_GENERATED']);original=finite.RANGES
   try:
    finite.RANGES=original+game.EXTRA;finite.extract(raw,elf,tmp/'completion.inc')
   finally:finite.RANGES=original
   loops.extract(raw,elf,tmp/'loops.inc');extract_history(raw,elf,tmp/'original_history.inc')
   text=(tmp/'completion.inc').read_text().replace('goto L_003A1C78;','throw std::runtime_error("unexpected queue publication branch");')
   text=text.replace('L_003A1D44:\n','L_003A1D44:\n proof::observe_loop(c,0x3a1d44);\n')
   (tmp/'native_music_game_loop_aot.inc').write_text(text+(tmp/'loops.inc').read_text().replace('using namespace proof;', 'using namespace proof;using proof::ld8;using proof::ld16;using proof::ld32;using proof::ld64;using proof::st8;using proof::st16;using proof::st32;using proof::st64;'))
   base=(ROOT/'tests/audio/native_music_game_source_cpu.cpp').read_text().replace('r.member==17','r.member==17').replace('.w[0]=17;','.w[0]=17;')
   (tmp/'native_music_game_source_cpu.cpp').write_text(base)
   fixture=(ROOT/'tests/audio/native_music_game_loop_aot_cpu.cpp').read_text()
   fixture=checked_replace(fixture,'#include "native_music_game_loop_aot.inc"','#include "native_music_game_loop_aot.inc"\n#include "original_history.inc"')
   a=fixture.index(' case 298:');b=fixture.index(' default:',a)
   fixture=fixture[:a]+' case 298:++snapshots;history_original::unit_00A8(c,entry,0);return;\n case 299:++restores;history_original::unit_00A8(c,entry,0);return;\n'+fixture[b:]
   old='std::int16_t sample(unsigned frame,bool right){return static_cast<std::int16_t>(right?32767-((frame*7919u)%65536u):((frame*7919u)%65536u)-32768);}'
   new='std::vector<std::int16_t> real_pcm;std::int16_t sample(unsigned frame,bool right){return real_pcm.at(frame*2+unsigned(right));}'
   self.assertIn(old,fixture);fixture=checked_replace(fixture,old,new)
   fixture='#include <fstream>\n'+fixture
   fixture=checked_replace(fixture,'const unsigned total=start+length,header=64;',f'const unsigned total=start+length,header={header_bytes};')
   fixture=checked_replace(fixture,'  Context context;setup(context,header,version,false,total);',f'  Context context;setup(context,header,version,false,{frames});')
   marker='\n  st16(D+36,1);'
   fixture=checked_replace(fixture,marker,'\n  {std::ifstream h(std::filesystem::path(manifest).parent_path()/"private-header.bin",std::ios::binary);h.read((char*)g_ram+HEAD,header);assert(unsigned(h.gcount())==header);}'+marker)
   fixture=checked_replace(fixture,'st16(D+36,1);',f'st16(D+36,1);st16(D+38,{int.from_bytes(raw_header[38:40],"big")});w(D+32,{int.from_bytes(raw_header[32:34],"big",signed=True)});')
   fixture=checked_replace(fixture,'.w[0]=17;','.w[0]=17;',2)
   marker=' std::vector<std::uint8_t> reference(kRamSize);Cpu reference_cpu{};'
   fixture=checked_replace(fixture,marker,marker+f'\n {{std::ifstream w(std::filesystem::path(manifest).parent_path()/"private-reference.wav",std::ios::binary);w.seekg(44);real_pcm.resize({frames}*2);w.read((char*)real_pcm.data(),real_pcm.size()*2);assert(std::size_t(w.gcount())==real_pcm.size()*2);}}')
   fixture=checked_replace(fixture,'st16(L+(position+i)*2,777);st16(R+(position+i)*2,888);','st16(L+(position+i)*2,sample(begin+offset+i,false));st16(R+(position+i)*2,sample(begin+offset+i,true));')
   fixture=checked_replace(fixture,'==777','==sample(begin+offset+i,false)')
   fixture=checked_replace(fixture,'==888','==sample(begin+offset+i,true)')
   marker='   if(segment==0)original_intro::run(c);else original_repeat::run(c);'
   fixture=checked_replace(fixture,marker,'   const unsigned tail=segment?total:start;st16(J+40,sample(tail-1,false));st16(J+44,sample(tail-2,false));st16(J+42,sample(tail-1,true));st16(J+46,sample(tail-2,true));\n'+marker+'\n   assert(proof::ld16(J+40)==std::uint16_t(sample(start-1,false))&&proof::ld16(J+44)==std::uint16_t(sample(start-2,false))&&proof::ld16(J+42)==std::uint16_t(sample(start-1,true))&&proof::ld16(J+46)==std::uint16_t(sample(start-2,true)));')
   fixture=checked_replace(fixture,'assert(!std::memcmp(g_ram,reference.data(),L));assert(!std::memcmp(g_ram+R+8192,reference.data()+R+8192,kRamSize-R-8192));','assert(!std::memcmp(g_ram,reference.data(),kRamSize));')
   fixture=checked_replace(fixture,'  replacement_observe(c,0x3a1608);','  const std::vector<std::uint8_t> header_before(g_ram,g_ram+kRamSize);replacement_observe(c,0x3a1608);if(fault==6||fault==7||fault==8)assert(!replacement_stats().frames&&!std::memcmp(header_before.data(),g_ram,kRamSize));')
   fixture=checked_replace(fixture,'header+total/32*36','header+(total+31)/32*36',2)
   fixture=checked_replace(fixture,'const auto frames=std::min(limit-offset,256u),position=published%2048;','const auto frames=std::min(limit-offset,256u),decoded=(frames+31)/32*32,position=published%2048;')
   fixture=checked_replace(fixture,'w(J+16,frames/16);w(J+28,frames/16);','w(J+16,decoded/16);w(J+28,decoded/16);')
   fixture=checked_replace(fixture,'for(unsigned i=0;i<frames;++i){st16','for(unsigned i=0;i<decoded;++i){st16')
   fixture=checked_replace(fixture,'st32(SP+32,frames/32*36);','st32(SP+32,decoded/32*36);')
   fixture=checked_replace(fixture,'const unsigned tail=segment?total:start;','const unsigned tail=segment?(total+31)/32*32:start;')
   fixture=checked_replace(fixture,'    original_done::run(c,0x399688);','    original_done::run(c,0x399688);assert(proof::ld32(D+144)==frames&&proof::ld32(D+148)==decoded/32*36&&proof::ld32(D+136)==999+published+frames);')
   fixture=checked_replace(fixture,'    published+=frames;offset+=frames;','    assert(proof::ld32(T+52)==begin+offset+frames);published+=frames;offset+=frames;')
   fixture=checked_replace(fixture,'\n    observe_loop(c,0x399688);','\n    if(replacing&&decoded>frames&&(fault==11||fault==12)){if(fault==11)w(D+112,frames+1);else w(D+96,position+frames);const auto old=replacement_stats().frames;const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);observe_loop(c,0x399688);assert(replacement_stats().frames==old&&!std::memcmp(before.data(),g_ram,kRamSize));return 0;}\n    observe_loop(c,0x399688);')
   fixture=checked_replace(fixture,'fault!=9&&fault!=10&&','fault!=9&&fault!=10&&fault!=11&&fault!=12&&')
   fixture=checked_replace(fixture,'    original_done::run(c,0x399688);','    for(unsigned i=frames;i<decoded;++i){assert(proof::load<std::int16_t>(L+(position+i)*2)==sample(begin+offset+i,false)&&proof::load<std::int16_t>(R+(position+i)*2)==sample(begin+offset+i,true));}\n    original_done::run(c,0x399688);')
   cpp=tmp/'pipeline.cpp';cpp.write_text(fixture);exe=tmp/'pipeline';runtime=ROOT/'upstream/runtime/runtime/src/iop'
   cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'tests'),'-I'+str(ROOT/'tests/audio'),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(runtime),str(cpp),str(ROOT/'native/at1_native_music.cpp'),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90)
   (tmp/'private-header.bin').write_bytes(raw_header);manifest=tmp/'manifest.txt';manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "private-reference.wav" {start} {end} - -\n')
   for mode in (1,2,3):
    subprocess.run([str(exe),str(manifest),str(start),str(end-start),str(mode),'4','0'],check=True,timeout=180)
   for fault in (6,8,9,10,11,12):
    subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4',str(fault)],check=True,timeout=180)
   for key,point in [(16,start),(17,start+32)]:
    manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 {key} "private-reference.wav" {point} {end} - -\n')
    subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4','7'],check=True,timeout=30)
   manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "private-reference.wav" {start} {end} 0 {frames-8}\n')
   subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4','7'],check=True,timeout=30)
   manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "private-reference.wav" {start} {end} - -\n')
   header_copy=bytearray(raw_header);header_copy[12:16]=(frames-8).to_bytes(4,'big');(tmp/'private-header.bin').write_bytes(header_copy)
   subprocess.run([str(exe),str(manifest),str(start),str(end-start),'1','4','7'],check=True,timeout=30)

if __name__=='__main__':unittest.main()

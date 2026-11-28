from pathlib import Path
import shutil,struct,subprocess,tempfile,unittest,wave
ROOT=Path(__file__).resolve().parents[2]
class NativePcm24(unittest.TestCase):
 def test_wav_flac_conversion_bounds_and_cache(self):
  if not shutil.which('ffmpeg'):self.skipTest('synthetic FLAC encoder required')
  code=r'''
#include "native_lossless_music.hpp"
#include <array>
#include <cassert>
#include <fstream>
#include <vector>
int main(int argc,char**argv){assert(argc==2);using namespace ps2::iop::native_music;auto root=std::filesystem::path(argv[1]);
 std::ifstream input(root/"expected.bin",std::ios::binary);std::vector<char> bytes((std::istreambuf_iterator<char>(input)),{});
 auto sample=[&](std::size_t i){unsigned v=static_cast<unsigned char>(bytes[i*2])|(unsigned(static_cast<unsigned char>(bytes[i*2+1]))<<8);return v<32768?int(v):int(v)-65536;};
 const auto frames=bytes.size()/4;
 for(const auto*name:{"track.wav","track.flac","extensible.wav","data-first.wav"}){
  LosslessMusicCatalog c;TrackKey k{0,17};assert(c.add(k,root/name));auto d=c.describe(k);assert(d&&d->source_bits==24&&d->frame_count==frames);
  std::array<std::int16_t,73> l,r;
  for(std::size_t at=0;at<frames;){auto n=std::min<std::size_t>(73,frames-at);assert(c.replace(k,at,std::span(l).first(n),std::span(r).first(n)));for(std::size_t i=0;i<n;++i){assert(l[i]==sample((at+i)*2)&&r[i]==sample((at+i)*2+1));}at+=n;}
  for(unsigned i=0;i<200;++i){const auto at=(i%2)*4096;assert(c.replace(k,at,l,r));assert(l[0]==sample(at*2));}
  l.fill(111);r.fill(222);assert(!c.replace(k,frames-1,l,r));for(auto v:l)assert(v==111);for(auto v:r)assert(v==222);
  std::uint64_t verified=0;assert(c.verify_pcm(k,&verified)&&verified==frames&&c.active_reader_count()==0);
  LosslessMusicCatalog sliced;assert(sliced.add(k,root/name,FrameLoop{2,91},SourceWindow{37,137}));
  assert(sliced.replace(k,85,l,r));for(unsigned i=0;i<l.size();++i){auto at=85+i;if(at>=91)at=2+(at-91)%89;assert(l[i]==sample((37+at)*2));}
 }
 {LosslessMusicCatalog c;TrackKey k{0,17};assert(c.add(k,root/"truncated24.flac"));std::array<std::int16_t,73> l,r;l.fill(111);r.fill(222);assert(!c.replace(k,frames-73,l,r));for(auto v:l)assert(v==111);for(auto v:r)assert(v==222);std::uint64_t prefix=0;assert(!c.verify_pcm(k,&prefix)&&prefix<frames);}
 for(const auto*name:{"bad-rate.wav","bad-valid-bits.wav","bad-align.wav","bad-size.wav"}){LosslessMusicCatalog c;assert(!c.add({0,17},root/name));}
}
'''
  with tempfile.TemporaryDirectory() as temp:
   root=Path(temp);values=[-8388608,-8388607,-8388480,-385,-384,-383,-257,-256,-255,-129,-128,-127,-1,0,1,127,128,129,255,256,257,383,384,385,8388479,8388480,8388607]
   frames=[(values[i%len(values)],values[i%len(values)] if i%3==0 else values[-1-i%len(values)]) for i in range(10000)]
   quant=lambda v:max(-32768,min(32767,round(v/256)))
   pcm=b''.join((v&0xffffff).to_bytes(3,'little') for pair in frames for v in pair)
   (root/'expected.bin').write_bytes(b''.join(struct.pack('<h',quant(v)) for pair in frames for v in pair))
   with wave.open(str(root/'track.wav'),'wb') as f:f.setnchannels(2);f.setsampwidth(3);f.setframerate(48000);f.writeframes(pcm)
   subprocess.run(['ffmpeg','-nostdin','-v','error','-i',str(root/'track.wav'),'-c:a','flac','-sample_fmt','s32','-bits_per_raw_sample','24','-frame_size','1024',str(root/'track.flac')],check=True,timeout=30)
   (root/'truncated24.flac').write_bytes((root/'track.flac').read_bytes()[:-20])
   fmt=struct.pack('<HHIIHH',1,2,48000,288000,6,24)
   def wav(name,fmt,data_first=False):
    chunks=[b'fmt '+struct.pack('<I',len(fmt))+fmt,b'data'+struct.pack('<I',len(pcm))+pcm]
    if data_first:chunks.reverse()
    body=b'WAVE'+b''.join(chunks);(root/name).write_bytes(b'RIFF'+struct.pack('<I',len(body))+body)
   extensible=struct.pack('<HHIIHHHHI',0xfffe,2,48000,288000,6,24,22,24,3)+bytes.fromhex('0100000000001000800000aa00389b71')
   wav('extensible.wav',extensible);wav('data-first.wav',fmt,True)
   bad=bytearray(fmt);struct.pack_into('<I',bad,4,44100);wav('bad-rate.wav',bad)
   bad=bytearray(extensible);struct.pack_into('<H',bad,18,20);wav('bad-valid-bits.wav',bad)
   bad=bytearray(fmt);struct.pack_into('<H',bad,12,4);wav('bad-align.wav',bad)
   bad=bytearray((root/'track.wav').read_bytes());struct.pack_into('<I',bad,40,len(pcm)-2);(root/'bad-size.wav').write_bytes(bad)
   src=root/'test.cpp';src.write_text(code);exe=root/'test';runtime=ROOT/'upstream/runtime/runtime/src/iop'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(runtime),str(src),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   subprocess.run([str(exe),str(root)],check=True,timeout=30)
if __name__=='__main__':unittest.main()

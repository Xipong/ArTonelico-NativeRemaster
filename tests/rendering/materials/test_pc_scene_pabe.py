
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import subprocess,tempfile,unittest,os
ROOT=Path(__file__).resolve().parents[3]
class Pabe(unittest.TestCase):
 def test_admission(self):
  s=(ROOT/'upstream/runtime/runtime/src/render/gpu/hwdraw.cpp').read_text()
  code='#include <at1/hal.h>\n#include <algorithm>\n#include <cstdint>\n#include <cassert>\n#include <initializer_list>\nfloat g_round=.496f;\n'
  renderer=(ROOT/'upstream/runtime/runtime/src/render/renderer.hpp').read_text()
  first=renderer.index('enum Psm :')
  code+=renderer[first:renderer.index('};',first)+2]+'\n'
  code+=s[s.index('enum Factor {'):s.index('struct Rect {')]+'\n'
  code+='''int main(){unsigned s[40]{};s[0]=2048|1024|8|512;s[3]=1;s[6]=0x31;s[7]=(2<<14)|(2<<16)|(1<<18)|(2<<8);s[9]=64;
 s[0]&=~(8u|1024u);const auto no_blend=classify(s,true);
 s[0]|=1024u;const auto no_blend_pabe=classify(s,true);
 assert(no_blend.ok&&no_blend_pabe.ok&&!no_blend_pabe.blend);
 s[0]|=8u;
 auto h=classify(s,true);assert(h.ok&&!h.skip&&h.zwrite&&h.mask==7);
 for(unsigned at=0;at<8;++at) for(unsigned fail=0;fail<4;++fail){
  s[0]|=64;s[7]=(s[7]&~55u)|at|(fail<<4);
  auto a=classify(s,true);
  assert(a.ok);
  assert(a.skip==(at==0&&fail==0));
  if(at==0&&fail==1) assert(!a.zwrite&&a.mask==7);
  if(at==0&&fail==2) assert(a.zwrite&&a.mask==0);
 }
 s[0]&=~(64u|128u);
 for(unsigned format:{0u,1u,2u,10u})for(unsigned reverse:{0u,1u}) {
  s[3]=format;s[7]=(2u<<8)|(2u<<16)|(1u<<18)|(reverse?(2u<<12):(2u<<14));
  for(unsigned mask:{0u,1u,0xff000000u})for(unsigned fix:{0u,1u,64u,128u,129u,255u}) {
   s[4]=mask;s[9]=fix;const auto result=classify(s,true);
   assert(result.ok&&!result.skip&&result.zwrite);
  }
 }
 s[3]=3;assert(!classify(s,true).ok);
 s[3]=1;s[6]=0x3f;assert(!classify(s,true).ok);
 }'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code);subprocess.run(['g++','-std=c++20','-fsanitize=address,undefined','-no-pie','-I'+str(ROOT/'native/hal/include'),str(p/'t.cpp'),'-o',str(p/'t')],check=True);subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))

if __name__=='__main__':unittest.main()

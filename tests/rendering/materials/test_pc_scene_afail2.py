"""Production classifier: exact scene depth-only alpha failures; no retail assets."""
from pathlib import Path
import subprocess, tempfile, unittest, os
ROOT=Path(__file__).resolve().parents[3]
class Admission(unittest.TestCase):
 def test_classifier(self):
  src=(ROOT/'upstream/runtime/runtime/src/render/gpu/hwdraw.cpp').read_text()
  code='#include <at1/hal.h>\n#include <algorithm>\n#include <cstdint>\n#include <cassert>\n#include <cstdio>\nfloat g_round=.496f;\n'
  renderer=(ROOT/'upstream/runtime/runtime/src/render/renderer.hpp').read_text()
  first=renderer.index('enum Psm :')
  code+=renderer[first:renderer.index('};',first)+2]+'\n'
  code+=src[src.index('enum Factor {'):src.index('struct Rect {',src.index('enum Factor {'))]+ '\n'
  code+='''int main(){unsigned n=0;unsigned s[48]{};s[3]=1;s[6]=0x31;
  for(unsigned at=2;at<8;++at)for(unsigned z=0;z<4;++z)for(unsigned mask=0;mask<2;++mask){
   s[0]=2048|64|512|(mask?32:0);s[7]=at|(2<<4)|(z<<8);s[4]=0;
   auto scene=classify(s,true);
   assert(scene.ok);assert(scene.skip==(z==0));
   if(z){assert(scene.zwrite==!mask);assert(scene.mask==7);}++n;
  }
  s[0]=2048|64;s[7]=6|(2<<4);auto no_z=classify(s,true);assert(no_z.ok&&!no_z.zwrite);++n;
  s[3]=0;s[0]|=128;assert(classify(s,true).ok);++n;s[0]&=~128u;s[3]=1;
  // PABE is inert with ABE disabled; enabling ABE needs a proven equation.
  s[0]|=1024;auto pabe_off=classify(s,true);assert(pabe_off.ok&&!pabe_off.blend);++n;
  s[0]|=8;assert(classify(s,true).ok);++n;s[0]&=~(1024u|8u);
  s[4]=1;assert(classify(s,true).ok);++n;
  s[3]=3;assert(!classify(s,true).ok);++n;
  std::printf("PASS scene AFAIL2 admission %u cases\\n",n);
 }'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'test.cpp').write_text(code)
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie','-I'+str(ROOT/'native/hal/include'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
   subprocess.run([str(p/'test')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()

from pathlib import Path
import subprocess,tempfile,unittest,os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[1]
class Pabe(unittest.TestCase):
 def test_admission(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
  code='#include <algorithm>\n#include <cstdint>\n#include <cassert>\nfloat g_round=.496f;\n'
  for start in ['enum Factor {','struct Look {','bool scene_ct24_dest_alpha(','bool blend_of(','Look classify(','Look pabe_unblended(']:
   code+=scope(s,start)+(';' if start.endswith('{') else '')+'\n'
  code+='''int main(){unsigned s[40]{};s[0]=2048|1024|8|512;s[3]=1;s[6]=0x31;s[7]=(2<<14)|(2<<16)|(1<<18)|(2<<8);s[9]=64;
 auto h=classify(s,true,true);assert(h.ok&&!h.skip&&h.pabe_pass==1&&h.zwrite&&h.mask==7);
 assert(!classify(s,true,false).ok);auto l=pabe_unblended(h);assert(l.pabe_pass==2&&!l.blend&&!l.premul&&l.zwrite&&l.ztest==h.ztest&&l.mask==7);assert(!(l==h));
 for(unsigned at=0;at<8;++at){s[0]|=64;s[7]=(s[7]&~7u)|at;auto a=classify(s,true,true);assert(a.ok);for(unsigned fail=1;fail<4;++fail){s[7]|=fail<<4;assert(!classify(s,true,true).ok);s[7]&=~48u;}}
 s[0]&=~64u;s[9]=129;assert(!classify(s,true,true).ok);s[9]=64;s[3]=0;assert(!classify(s,true,true).ok);s[3]=1;s[0]|=128;assert(classify(s,true,true).skip);s[0]&=~128u;s[4]=1;assert(!classify(s,true,true).ok);
 }'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code);subprocess.run(['g++','-std=c++20','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True);subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
  self.assertIn('l.pabe_pass << 24',s)
  self.assertIn('if (l.pabe_pass == 1) take(pipe_state(pabe_unblended(l), false, false));',s)
  self.assertIn('return l.pabe_pass || l.two_pass',s)
  self.assertIn('if (r.look.pabe_pass == 1)',s)
if __name__=='__main__':unittest.main()

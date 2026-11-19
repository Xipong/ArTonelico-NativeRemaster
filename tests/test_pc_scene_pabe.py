from pathlib import Path
import subprocess,tempfile,unittest,os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[1]
class Pabe(unittest.TestCase):
 def test_admission(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
  code='#include <algorithm>\n#include <cstdint>\n#include <cassert>\n#include <initializer_list>\nfloat g_round=.496f;\n'
  for start in ['enum Factor {','struct Look {','bool scene_ct24_dest_alpha(','bool blend_of(','Look classify(','Look pabe_unblended(']:
   code+=scope(s,start)+(';' if start.endswith('{') else '')+'\n'
  code+='''int main(){unsigned s[40]{};s[0]=2048|1024|8|512;s[3]=1;s[6]=0x31;s[7]=(2<<14)|(2<<16)|(1<<18)|(2<<8);s[9]=64;
 s[0]&=~(8u|1024u);const auto no_blend=classify(s,true);
 s[0]|=1024u;const auto no_blend_pabe=classify(s,true);
 assert(no_blend.ok&&no_blend_pabe==no_blend&&!no_blend_pabe.blend&&!no_blend_pabe.pabe_pass);
 s[0]|=8u;
 auto h=classify(s,true);assert(h.ok&&!h.skip&&h.pabe_pass==1&&h.zwrite&&h.mask==7);
 auto l=pabe_unblended(h);assert(l.pabe_pass==2&&!l.blend&&!l.premul&&l.zwrite&&l.ztest==h.ztest&&l.mask==7);assert(!(l==h));
 for(unsigned at=0;at<8;++at) for(unsigned fail=0;fail<4;++fail){
  s[0]|=64;s[7]=(s[7]&~55u)|at|(fail<<4);
  auto a=classify(s,true);
  assert(a.ok==(fail!=3));
  if(!a.ok) continue;
  assert(a.two_pass==(at>=2&&(fail==1||fail==2)));
  assert(a.skip==(at==0&&fail==0));
  if(at==0&&fail==1) assert(!a.zwrite&&a.mask==7);
  if(at==0&&fail==2) assert(a.zwrite&&a.mask==0);
  if(a.two_pass) assert(pabe_unblended(a).two_pass);
 }
 s[7]&=~48u;
 s[0]&=~64u;s[9]=129;assert(!classify(s,true).ok);s[9]=64;s[3]=2;assert(!classify(s,true).ok);s[3]=1;s[0]|=128;assert(classify(s,true).skip);s[0]&=~128u;s[4]=1;assert(!classify(s,true).ok);
 const auto depth=s[7]&(3u<<8);
 for(unsigned format=0;format<=1;++format) for(unsigned reverse=0;reverse<=1;++reverse) {
  s[3]=format;s[7]=depth|(2u<<16)|(1u<<18)|(reverse?(2u<<12):(2u<<14));
  for(unsigned masked=0;masked<=1;++masked) for(unsigned fix:{0u,1u,64u,128u}){
   s[4]=masked?0xff000000:0;s[9]=fix;
   const auto h=classify(s,true), plain=pabe_unblended(h);
   assert(h.ok&&!h.skip&&h.pabe_pass==1&&h.zwrite&&!h.alpha_out&&!h.alpha_two&&!h.two_pass);
   assert(h.op==(reverse?2u:0u)&&h.premul==(reverse?2u:1u)&&h.mask==((format||masked)?7u:15u));
   assert(plain.pabe_pass==2&&plain.mask==h.mask&&plain.zwrite&&plain.ztest==h.ztest);
   
  }
 }
 s[4]=0;s[7]&=~(3u<<16);assert(!classify(s,true).ok); // variable source alpha factor
 }'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code);subprocess.run(['g++','-std=c++20','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True);subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
  self.assertIn('l.pabe_pass << 24',s)
  self.assertIn('pipeline_for(pabe_unblended(l), false, false)',s)
  self.assertIn('return l.pabe_pass || l.two_pass',s)
  self.assertIn('if (r.look.pabe_pass == 1)',s)
if __name__=='__main__':unittest.main()


import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import subprocess,tempfile,unittest,os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[3]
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
  self.assertIn('return l.pabe_pass || l.two_pass',s)
  self.assertIn('if (r.look.pabe_pass == 1)',s)
 def test_pipeline_cache_and_bounded_diagnostics(self):
  runtime=ROOT/'upstream/runtime/runtime'
  with tempfile.TemporaryDirectory() as d:
   binary=Path(d)/'pipeline-trace'
   subprocess.run(['g++','-std=c++20','-O1','-Wno-subobject-linkage','-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                   '-pthread','-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),
                   '-I'+str(runtime.parent/'engine/include'),
                   '-I'+str(ROOT/'tests/vendor/wgpu-native/include'),
                   str(ROOT/'tests/rendering/materials/pc_scene_pipeline_trace_cpu.cpp'),'-o',str(binary)],check=True)
   env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
   off=subprocess.run([str(binary)],check=True,env=env,capture_output=True,text=True)
   self.assertNotIn('[hw-pipeline]',off.stderr)
   on=subprocess.run([str(binary)],check=True,env=dict(env,PS2_HITCH_LOG='30'),capture_output=True,text=True)
   direct=subprocess.run([str(binary)],check=True,env=dict(env,PS2_HW_PIPELINE_LOG='1'),capture_output=True,text=True)
   self.assertEqual(direct.stderr.count('[hw-pipeline] site='),64)
   lines=[line for line in on.stderr.splitlines() if line.startswith('[hw-pipeline] site=')]
   self.assertEqual(len(lines),64)
   self.assertEqual(on.stderr.count('[hw-pipeline] budget exhausted'),1)
   self.assertTrue(all(len(line)<350 for line in lines))
   color,complement,depth,alpha,failed=lines[:5]
   for line in lines[:4]:
    self.assertIn('site=admit frame=1310 command=4 primitive=2 setup=1 fbp=118 ',line)
    self.assertIn('polls=0 result=ok',line)
   self.assertIn('depth=0 alpha=0 bmode=1 rgba8=0 pabe=1',color)
   self.assertIn('depth=0 alpha=0 bmode=0 rgba8=0 pabe=2',complement)
   self.assertIn('depth=1 alpha=0',depth)
   self.assertIn('depth=0 alpha=1',alpha)
   self.assertEqual(len({line.split('key=')[1].split()[0] for line in lines[:5]}),5)
   self.assertIn('site=encode',failed)
   self.assertIn('polls=1 result=failed',failed)
   self.assertGreater(float(color.split('create_ms=')[1].split()[0]),5.0)
   self.assertGreater(float(failed.split('poll_ms=')[1].split()[0]),5.0)
   for mode in ('title-stock', 'title-localized'):
    with self.subTest(mode=mode):
     run=subprocess.run([str(binary),mode],check=True,env=dict(env,PS2_HW_PIPELINE_LOG='1'),capture_output=True,text=True)
     rows=[line for line in run.stderr.splitlines() if 'key=0x00907013' in line]
     if mode == 'title-localized':
      self.assertEqual(len(rows),1)
      self.assertIn('site=startup',rows[0])
      self.assertIn('bmode=2 rgba8=1 pabe=0',rows[0])
      self.assertIn('result=ok',rows[0])
     else:
      self.assertEqual(rows,[])
   for mode, outcome in [('batch-ready','ready'), ('batch-retry','retry_serial')]:
    with self.subTest(mode=mode):
     run=subprocess.run([str(binary),mode],env=dict(env,PS2_HW_PIPELINE_LOG='1'),capture_output=True,text=True)
     self.assertEqual(run.returncode,0,run.stderr)
     self.assertIn('result='+outcome,next(row for row in run.stderr.splitlines() if row.startswith('[hw-pipeline-startup]')))
     self.assertEqual(run.stderr.count('result=pending_batch_validation'),11)
   for mode in ('startup', 'startup-dual', 'startup-retry', 'startup-recovered', 'startup-disabled'):
    with self.subTest(mode=mode):
     run=subprocess.run([str(binary),mode],env=dict(env,PS2_HW_PIPELINE_LOG='1'),capture_output=True,text=True)
     self.assertEqual(run.returncode,0,run.stderr)
     rows=[row for row in run.stderr.splitlines() if row.startswith('[hw-pipeline] site=')]
     if mode=='startup-disabled':
      self.assertEqual(rows,[])
      continue
     retry=mode in ('startup-retry','startup-recovered')
     cases=[(0,0,1,'0x00007035','frame=1310 command=7 primitive=0 setup=0 fbp=4480'),
            (0,1,1,'0x00807035','frame=30226 command=6 primitive=180 setup=93 fbp=4480'),
            (0,1,4,'0x04807034','frame=1309 command=2 primitive=0 setup=0 fbp=4480'),
            (0,0,2,'0x00107013','frame=1342 command=7 primitive=10 setup=10 fbp=4480'),
            (0,0,2,'0x08107013','frame=1342 command=7 primitive=10 setup=10 fbp=4480'),
            (0,0,2,'0x00507213','frame=30529 command=24 primitive=203 setup=101 fbp=4480'),
            (0,0,3,'0x00207313','frame=24502 command=2 primitive=13 setup=13 fbp=0'),
            (0,0,0,'0x00007802','frame=7 command=0 primitive=0 setup=0 fbp=4480'),
            (0,0,1,'0x00017a35','frame=8182 command=2 primitive=2 setup=2 fbp=0'),
            (1,0,0,'0x00037a35','frame=8182 command=2 primitive=2 setup=2 fbp=0'),
            (0,0,3,'0x00607313','frame=33985 command=16 primitive=0 setup=0 fbp=0')]
     self.assertEqual(len(rows),len(cases)*(2 if retry else 1))
     for i,(depth,rgba8,bmode,key,site) in enumerate(cases):
      startup=rows[i]
      self.assertIn('site=startup ',startup)
      self.assertIn(f'key={key} entry=fs depth={depth} alpha=0 bmode={bmode} rgba8={rgba8} pabe=0',startup)
      self.assertIn('polls=1 result=failed' if retry else 'polls=0 result=ok',startup)
      if retry:
       self.assertIn(f'site=admit {site} key={key}',rows[i+len(cases)])
       self.assertIn('polls=1 result=failed' if mode=='startup-retry' else 'polls=0 result=ok',rows[i+len(cases)])
if __name__=='__main__':unittest.main()

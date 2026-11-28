
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import unittest,subprocess,tempfile,os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[3]
class Bounds(unittest.TestCase):
 def test_payload(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
  code='#include <span>\n#include <cstdint>\n#include <cassert>\n'+scope(s,'bool scene_replacement_payload(')
  code+='''int main(){unsigned h[8]={3,5,7,0,0,5,7,1};
  for(unsigned f=1;f<=4;++f)for(unsigned flag:{0u,256u}){h[7]=f|flag;unsigned n=f==4?35:f==1?8:16;assert(scene_replacement_payload(h,3+n));assert(!scene_replacement_payload(h,2+n));}
  h[7]=4|512;assert(!scene_replacement_payload(h,1000));h[7]=5;assert(!scene_replacement_payload(h,1000));
  h[7]=4;h[1]=0;assert(!scene_replacement_payload(h,1000));h[1]=8193;assert(!scene_replacement_payload(h,~0u));h[1]=5;h[5]=2;assert(!scene_replacement_payload(h,1000));h[5]=5;h[0]=~0u;assert(!scene_replacement_payload(h,1000));
  assert(!scene_replacement_payload(std::span(h,7),1000));}'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code);subprocess.run(['g++','-std=c++20','-include','initializer_list','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True);subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()

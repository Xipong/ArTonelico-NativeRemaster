"""Actual PC scene vertex builder versus the source line coverage contract."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import subprocess
import os
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[3]

def test_discrete_lines_points(tmp_path):
    hw=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
    code='''#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <iostream>
'''+scope(hw,'struct Vtx {')+';\nstruct {std::vector<Vtx> vertices;} LV;\nfloat f(unsigned u){return std::bit_cast<float>(u);}\n'
    code+=scope(hw,'void corner(')+'\n'+scope(hw,'bool scene_line_channel(')+'\n'+scope(hw,'bool scene_discrete_shape_ok(')+'\n'+scope(hw,'void scene_discrete_shape_vertices(')+'\n'+scope(hw,'std::uint32_t scene_edge(')+'\n'+scope(hw,'void scene_discrete_target_edges(')+'\n'
    code+='''
int checks=0, admitted=0, refused=0;
void ck(bool b){++checks;if(!b)throw std::runtime_error("oracle mismatch");}
int main(){
 std::array<unsigned,40>s{};s[0]=4;std::array<unsigned,28>r{};
 r[1]=2;r[12]=0x80406020;r[13]=0x40e080a0;r[11]=31|(231<<8);r[24]=10000;r[25]=std::bit_cast<unsigned>(-99.25f);
 r[15]=std::bit_cast<unsigned>(1.f);r[18]=std::bit_cast<unsigned>(7.f);r[17]=r[20]=std::bit_cast<unsigned>(1.f);
 // Integer, fractional, reverse, negative, steep, shallow, diagonal and zero.
 for(int x0=-17;x0<25;x0+=7)for(int y0=-9;y0<26;y0+=7)
 for(int dx=-49;dx<=49;dx+=7)for(int dy=-35;dy<=35;dy+=7){
  float ax=float(x0)/16,ay=float(y0)/16,bx=ax+float(dx)/4,by=ay+float(dy)/4;
  r[4]=std::bit_cast<unsigned>(ax);r[5]=std::bit_cast<unsigned>(ay);r[6]=std::bit_cast<unsigned>(bx);r[7]=std::bit_cast<unsigned>(by);
  int n=int(std::max(std::fabs(bx-ax),std::fabs(by-ay)));r[8]=n;
  if(!scene_discrete_shape_ok(s.data(),r.data())){++refused;continue;}++admitted;
  LV.vertices.clear();scene_discrete_shape_vertices(r.data(),9);ck(LV.vertices.size()==size_t(std::max(n,1))*6);
  for(int i=0;i<std::max(n,1);++i){float t=n?float(i)/n:0;
   // Source coverage contract: discrete cells at integer sample locations.
   float x=std::lround(ax+(bx-ax)*t),y=std::lround(ay+(by-ay)*t);
   const auto &v=LV.vertices[size_t(i)*6];ck(v.x==x&&v.y==y&&v.si==9);
   ck(v.r==float(int(32.f+128.f*t)));
   ck(v.fog==float(int(31.f+200.f*t)));
   ck(v.z==float((10000+std::floor(-99.25f*t))/16777216.0));
   const float xy[12]={x,y,x+1,y,x,y+1,x+1,y,x+1,y+1,x,y+1};
   for(int j=0;j<6;++j){const auto &c=LV.vertices[size_t(i)*6+j];ck(c.x==xy[2*j]&&c.y==xy[2*j+1]);ck(c.r==v.r&&c.fog==v.fog&&c.z==v.z);}
  }
 }
 ck(admitted>500&&refused>0);
 unsigned q;ck(!scene_line_channel(255,0,1,3,q));
 ck(scene_line_channel(0,255,1,8192,q)&&q==0);
 ck(scene_line_channel(200,200,2,3,q)&&q==200);
 ck(scene_line_channel(0,1,8191,8192,q)&&q==0); // .999877 + shader bias would wrongly become 1
 r[1]=3;r[4]=unsigned(-2);r[5]=7;LV.vertices.clear();ck(scene_discrete_shape_ok(s.data(),r.data()));scene_discrete_shape_vertices(r.data(),3);ck(LV.vertices.size()==6&&LV.vertices[0].x==-2&&LV.vertices[0].y==7);
 s[0]=512;s[23]=0xffffffffu;r[24]=0x1000000u;ck(!scene_discrete_shape_ok(s.data(),r.data()));r[24]=10000;
 s[0]=2;ck(!scene_discrete_shape_ok(s.data(),r.data()));
 s[0]=0;r[1]=2;r[4]=std::bit_cast<unsigned>(0.5f);r[5]=0;r[6]=std::bit_cast<unsigned>(2.5f);r[7]=0;r[8]=2;ck(!scene_discrete_shape_ok(s.data(),r.data()));
 // Logical-screen clipping at noninteger PC scales: the emitted cells may
 // be outside, but production scene_edge scissor rejects every such sample.
 for(unsigned width : {640u,1365u,2557u})for(int cell : {-2,-1,0,1,638,639,640,641,2048}) {
  unsigned visible=0;
  for(unsigned px=0;px<width;++px) {
   double logical=(double(px)+.5)*640/width;
   bool hit=logical>=cell&&logical<cell+1;
   if(hit)++visible;
   if(cell<0||cell>=640)ck(!hit);
  }
  unsigned a=scene_edge(unsigned(std::clamp(cell,0,640)),width,640);
  unsigned b=scene_edge(unsigned(std::clamp(cell+1,0,640)),width,640);
  ck(visible==b-a);
  LV.vertices.clear();r[1]=3;r[4]=unsigned(cell);r[5]=0;scene_discrete_shape_vertices(r.data(),0);
  scene_discrete_target_edges(0,width,448,640,448);
  ck(std::abs(LV.vertices[0].x*width/640-a)<0.001f);
  ck(std::abs(LV.vertices[1].x*width/640-b)<0.001f);
 }
 std::cout<<"admitted="<<admitted<<" refused="<<refused<<" checks="<<checks<<"\\n";
}
'''
    src=tmp_path/'lines.cpp';src.write_text(code);exe=tmp_path/'lines'
    flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_LINE_SANITIZE')=='1' else []
    subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-ffp-contract=off',*flags,str(src),'-o',str(exe)],check=True)
    result=subprocess.run([str(exe)],capture_output=True,text=True)
    assert result.returncode==0,result.stdout+result.stderr
    print(result.stdout)


def test_ordered_cell_run_contract():
    hw=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
    batch=scope(hw,'void scene_batch(')
    assert 'if (!scene_discrete_shape_ok(s,r))' in batch
    assert 'for (auto at=vertex_begin; at<LV.vertices.size(); at+=count)' in batch
    assert 'run.counts.push_back(static_cast<std::uint8_t>(count))' in batch
    assert 'const auto count = triangle ? 3u : 6u;' in batch

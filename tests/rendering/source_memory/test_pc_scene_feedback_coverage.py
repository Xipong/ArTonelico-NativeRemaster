"""Production feedback copy coverage; ordinary artwork remains continuous."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os
import subprocess
from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[3]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'


def vertex_source():
    source = (GPU / 'hwdraw.cpp').read_text()
    code = '''#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "at1_camera_projection.hpp"
#include "at1_scene_visibility.hpp"
namespace at1_scene_visibility = ps2::at1_scene_visibility;
'''
    code += scope(source, 'struct Vtx {') + ';\n'
    code += '''struct {std::vector<Vtx> vertices;} LV;
struct {bool valid=true;float x_scale=1.;unsigned width=0,height=0,logical_w=640,logical_h=448;
unsigned fbp=64,fbw=10,fpsm=0;void* gen=reinterpret_cast<void*>(1);} SC;
float f(unsigned x){return std::bit_cast<float>(x);}
constexpr unsigned kPrimWords=28,kSetupWords=40;
'''
    for name in ('void corner(', 'void scene_shape_vertices(', 'float scene_project_x(',
                 'std::uint32_t scene_projected_edge(', 'void scene_feedback_target_edges('):
        code += scope(source, name) + '\n'
    return code


def test_feedback_cell_coverage(tmp_path):
    source = (GPU / 'hwdraw.cpp').read_text()
    code = vertex_source()
    for name in ('bool scene_identity_feedback(', 'std::int32_t scene_feedback_shift(',
                 'bool scene_translated_feedback(', 'bool scene_feedback_phase(',
                 'bool scene_bilinear_feedback('):
        code += scope(source, name) + '\n'
    code += '''#include <cassert>
#include <iostream>
int main(){
 unsigned checks=0;const auto ck=[&](bool b){assert(b);++checks;};
 std::array<unsigned,28> r{};r[1]=1;r[13]=0x80402010;r[20]=std::bit_cast<unsigned>(1.f);
 const auto put=[&](unsigned at,float v){r[at]=std::bit_cast<unsigned>(v);};
 for(auto extent:{std::array<unsigned,2>{640,448},{1280,896},{1920,1440},{2557,1439},{3840,2160}})
 for(float scale:{1.f,.75f,.625f,4.f/7.f})for(bool full:{false,true})
 for(float x:{0.f,.0625f,.5f,100.25f,638.9375f})for(float y:{0.f,.0625f,31.5f,64.9375f,447.125f}) {
  SC.width=extent[0];SC.height=extent[1];SC.x_scale=scale;
  const float w=std::min(640.f-x,27.6875f),h=std::min(448.f-y,31.9375f);
  put(4,x);put(5,y);put(6,w);put(7,h);
  put(15,x*16);put(16,y*16);put(18,(x+w)*16);put(19,(y+h)*16);
  auto original=r;LV.vertices.clear();scene_shape_vertices(r.data(),7);
  const auto raw=LV.vertices;
  ck(raw[0].x==x&&raw[0].y==y&&raw[4].x==x+w&&raw[4].y==y+h);
  scene_feedback_target_edges(0,r.data(),full);ck(r==original);
  const auto physical=[&](float p,bool horizontal){
   double cell=std::ceil(p);
   if(horizontal&&!full) cell=float(double(scale)*cell+(1.-scale)*320.);
   const unsigned pixels=horizontal?SC.width:SC.height,logical=horizontal?640:448;
   return std::clamp(std::ceil(cell*pixels/logical-.5),0.,double(pixels));
  };
  const double px[2]={physical(x,true),physical(x+w,true)},py[2]={physical(y,false),physical(y+h,false)};
  const unsigned corner[6][2]={{0,0},{1,0},{0,1},{1,0},{1,1},{0,1}};
  for(unsigned i=0;i<6;++i){auto &v=LV.vertices[i];
   ck(std::abs(double(v.x)*SC.width/640-px[corner[i][0]])<.001);
   ck(std::abs(double(v.y)*SC.height/448-py[corner[i][1]])<.001);
   // Sampling coordinates, depth, color and material identity are untouched.
   auto copy=v;copy.x=raw[i].x;copy.y=raw[i].y;ck(!std::memcmp(&copy,&raw[i],sizeof copy));
  }
 }
 // Repair is reached only after the existing exact framebuffer-copy proof.
 SC.width=2560;SC.height=1440;SC.x_scale=1.f;
 std::array<unsigned,40>s{};s[0]=2|16;s[12]=64;s[13]=10;s[15]=10|(9u<<8);
 put(4,100.25f);put(5,64);put(6,31.6875f);put(7,31.9375f);
 put(15,100.25f*16);put(16,64*16);put(18,131.9375f*16);put(19,95.9375f*16);
 std::int32_t offset[2]{};unsigned phase[2]{};
 ck(scene_identity_feedback(s.data(),r.data(),false));
 ck(scene_translated_feedback(s.data(),r.data(),false,offset));
 ck(!scene_translated_feedback(s.data(),r.data(),true,offset));
 std::swap(r[15],r[18]);ck(!scene_translated_feedback(s.data(),r.data(),false,offset));
 std::swap(r[15],r[18]);put(6,-31.6875f);ck(!scene_translated_feedback(s.data(),r.data(),false,offset));
 put(6,31.6875f);s[0]&=~16u;ck(!scene_translated_feedback(s.data(),r.data(),false,offset));
 s[0]|=16u|16384u;r[1]|=0x100;
 ck(!scene_bilinear_feedback(s.data(),r.data(),false,offset,phase)); // fractional bilinear still refused
 // Exact phase at an odd width, for both signs and both wide projections.
 std::int32_t whole=0;unsigned frac=0;
 ck(scene_feedback_phase(160,2557,640,whole,frac,.75f)&&whole==29&&frac==247);
 ck(scene_feedback_phase(-160,2557,640,whole,frac,.75f)&&whole==-30&&frac==9);
 ck(scene_feedback_phase(64,2557,640,whole,frac,.625f)&&whole==9&&frac==253);
 ck(scene_feedback_phase(-64,2557,640,whole,frac,.625f)&&whole==-10&&frac==3);
 ck(!scene_feedback_phase(8,2557,640,whole,frac,.625f)); // cannot round the scaled width first
 ck(scene_feedback_shift(-8,640,640,1.f)==0);
 ck(scene_feedback_shift(-16,640,640,.625f)==-1);
 std::cout<<"feedback coverage checks="<<checks<<"\\n";
}
'''
    cpp, exe = tmp_path / 'coverage.cpp', tmp_path / 'coverage'
    cpp.write_text(code)
    subprocess.run(['g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    str(cpp), '-o', str(exe)], check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

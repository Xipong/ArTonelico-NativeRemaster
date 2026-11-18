#include "at1_battle_glyphs.hpp"
#include <cassert>
#include <fstream>
#include <random>
using at1::native_ui::Canvas;
void check(const Canvas &source, const Canvas &dense) {
 assert(dense.width==source.width && dense.height==source.height && dense.x==source.x && dense.y==source.y && dense.raster_scale==4);
 for(unsigned y=0;y<source.height;++y)for(unsigned x=0;x<source.width;++x){
  unsigned mass=0; const auto p=source.rgba[y*source.width+x];
  for(unsigned v=0;v<4;++v)for(unsigned u=0;u<4;++u){
   const auto q=dense.rgba[(4*y+v)*4*source.width+4*x+u]; mass+=q>>24;
   assert((q>>24)<=128); if(q>>24)assert((q&0xffffff)==(p&0xffffff));
   if(!(p>>24))assert(q==0);
  } assert(mass==16*(p>>24));
 }
}
int main(int argc,char **argv){
 using namespace at1::battle_glyphs;
 if(argc==4){
  Canvas c{0,0,26,14,{},1};c.rgba.resize(26*14);std::ifstream f(argv[1],std::ios::binary);f.read(reinterpret_cast<char*>(c.rgba.data()),c.rgba.size()*4);assert(f.gcount()==std::streamsize(c.rgba.size()*4));
  auto old=c;assert(reconstruct_original(c));
  std::ofstream out(argv[2],std::ios::binary);out.write(reinterpret_cast<char*>(c.rgba.data()),c.rgba.size()*4);return 0;
 }
 std::mt19937 rng(15);
 for(int run=0;run<500;++run){Canvas c{3,7,unsigned(1+rng()%160),unsigned(1+rng()%40),{},1};
  for(unsigned i=0;i<c.width*c.height;++i)c.rgba.push_back((rng()%129)<<24|rng()%0x1000000);
  auto old=c;assert(reconstruct_coverage(c));check(old,c);
 }
 // Edge reconstruction uses only source material colors and bounds total weight.
 for(int run=0;run<100;++run){Canvas c{0,0,26,14,{},1};for(unsigned i=0;i<26*14;++i)c.rgba.push_back((rng()%3)*64u<<24|0x323232);auto old=c;assert(reconstruct_original(c));unsigned a=0,b=0;for(auto p:old.rgba)a+=p>>24;for(auto p:c.rgba){b+=p>>24;assert((p>>24)<=128);if(p>>24)assert((p&0xffffff)==0x323232);}assert(std::abs(int(b)-int(a*16))*100<=int(a*16)*2);}
 Canvas ramp{0,0,5,1,{0,32u<<24,64u<<24,96u<<24,128u<<24},1};
 auto old=ramp;assert(reconstruct_coverage(ramp));check(old,ramp);assert((ramp.rgba[8]>>24)<64 && (ramp.rgba[11]>>24)>64);
 for(unsigned bad:{0u,2u,4u}){Canvas c{0,0,1,1,{128u<<24},bad};auto before=c;assert(!reconstruct_original(c));assert(c.rgba==before.rgba && c.raster_scale==before.raster_scale);}
 Canvas bad{0,0,1,1,{129u<<24},1};auto before=bad;assert(!reconstruct_original(bad));assert(bad.rgba==before.rgba);
 // Actual HP producer, including duplicate P-source check and atlas palette.
 std::vector<std::uint8_t> indices(256*128),palette(1024);
 for(unsigned a=0;a<129;++a){unsigned j=(a&~24u)|((a&8u)<<1)|((a&16u)>>1);palette[j*4]=50;palette[j*4+1]=50;palette[j*4+2]=50;palette[j*4+3]=a;}
 for(unsigned y=85;y<99;++y)for(unsigned x=192;x<246;++x)indices[y*256+x]=32*(x%4);
 for(unsigned y=85;y<99;++y)for(unsigned x=0;x<13;++x)indices[y*256+233+x]=indices[y*256+205+x];
 Atlas atlas{indices,palette};Canvas c;
 assert(render_stat(atlas,U"HP",at1::battle_materials::stats,c));assert(c.raster_scale==4 && c.width==26 && c.height==14);
 before=c;assert(!render_stat(atlas,U"HQ",at1::battle_materials::stats,c));assert(c.rgba==before.rgba);
 indices[85*256+233]^=1;assert(!render_stat(atlas,U"HP",at1::battle_materials::stats,c));assert(c.rgba==before.rgba);
}

#include "at1_battle_commands.hpp"
#include <cassert>
#include <iostream>
int main(){
 using at1::native_ui::Canvas;
 auto source=[](std::u32string_view text,Canvas &c){assert(!text.empty());c.width=256;c.height=40;c.raster_scale=4;c.rgba.assign(1024*160,0);for(unsigned y=10;y<90;++y)for(unsigned x=10;x<500;++x)c.rgba[y*1024+x]=0x80e0c0a0;return true;};
 for(unsigned i=0;i<10;++i){Canvas c;assert(at1::battle_commands::prepare(i,source,c));assert(c.width==91&&c.height==23&&c.raster_scale==4);for(int y=0;y<92;++y)for(int x=0;x<364;++x){const auto p=c.rgba[y*364+x];assert((p>>24)<=128);if(p>>24)assert(x>=2&&x<362&&y>=2&&y<90);}}
 Canvas c;c.width=99;assert(!at1::battle_commands::prepare(10,source,c)&&c.width==99);
 auto absent=[](std::u32string_view,Canvas&){return false;};assert(!at1::battle_commands::prepare(0,absent,c)&&c.width==99);
 auto badalpha=[&](std::u32string_view t,Canvas &v){source(t,v);v.rgba[0]=0xff000000;return true;};assert(!at1::battle_commands::prepare(0,badalpha,c)&&c.width==99);
 auto wide=[&](std::u32string_view t,Canvas &v){source(t,v);for(unsigned x=0;x<1024;++x)v.rgba[20*1024+x]=0x80000000;return true;};assert(!at1::battle_commands::prepare(0,wide,c)&&c.width==99);
 auto empty=[&](std::u32string_view t,Canvas &v){source(t,v);std::fill(v.rgba.begin(),v.rgba.end(),0);return true;};assert(!at1::battle_commands::prepare(0,empty,c)&&c.width==99);
 auto wrong=[&](std::u32string_view t,Canvas &v){source(t,v);v.raster_scale=2;return true;};assert(!at1::battle_commands::prepare(0,wrong,c)&&c.width==99);
 // A profile edit moves the actual pixels without changing the admitted slot.
 Canvas before,shifted,smaller;
 const at1::ui_layout::Commands defaults{17,0.5,16.5}, moved{17,1.5,17.5}, reduced{12,0.5,16.5};
 assert(at1::battle_commands::prepare(0,source,before,80,defaults));
 assert(at1::battle_commands::prepare(0,source,shifted,80,moved));
 assert(at1::battle_commands::prepare(0,source,smaller,80,reduced));
 for(int y=0;y<92;++y)for(int x=0;x<364;++x) {
  const auto expected=x>=4 && y>=4 ? before.rgba[(y-4)*364+x-4] : 0;
  assert(shifted.rgba[y*364+x]==expected);
 }
 const auto extent=[](const Canvas &value) {
  int left=364,right=-1,top=92,bottom=-1;
  for(int y=0;y<92;++y)for(int x=0;x<364;++x)if(value.rgba[y*364+x]>>24) {
   left=std::min(left,x);right=std::max(right,x);top=std::min(top,y);bottom=std::max(bottom,y);
  }
  return std::array{right-left+1,bottom-top+1};
 };
 assert((extent(before)==std::array{348,57}));
 assert((extent(smaller)==std::array{245,40}));
 for(const auto profile:{at1::ui_layout::Commands{25,0.5,16.5},
                         at1::ui_layout::Commands{17,0.2,16.5},
                         at1::ui_layout::Commands{17,0.5,24.0}})
  assert(!at1::battle_commands::prepare(0,source,c,80,profile) && c.width==99);
 std::cout<<"PASS command preparation, margins, alpha and unchanged fallback\n";
}

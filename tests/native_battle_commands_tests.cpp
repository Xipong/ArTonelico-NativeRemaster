#include "at1_battle_commands.hpp"
#include <cassert>
#include <iostream>
int main(){
 using at1::native_ui::Canvas;
 using at1::battle_commands::prepare;
 Canvas source;
 source.width=256; source.height=40; source.raster_scale=4; source.rgba.assign(1024*160,0);
 for(unsigned y=10;y<90;++y)for(unsigned x=10;x<500;++x)source.rgba[y*1024+x]=0x80e0c0a0;
 Canvas c;c.width=99;
 assert(!prepare({},80,c) && c.width==99);
 for(int invalid_baseline : {-1,9,161}) assert(!prepare(source,invalid_baseline,c) && c.width==99);
 auto invalid=source;
 invalid.rgba[0]=0xff000000;assert(!prepare(invalid,80,c) && c.width==99);
 invalid=source;
 for(unsigned x=0;x<1024;++x)invalid.rgba[20*1024+x]=0x80000000;
 assert(!prepare(invalid,80,c) && c.width==99);
 std::fill(invalid.rgba.begin(),invalid.rgba.end(),0);assert(!prepare(invalid,80,c) && c.width==99);
 invalid=source;invalid.raster_scale=2;assert(!prepare(invalid,80,c) && c.width==99);
 // A profile edit moves the actual pixels without changing the admitted slot.
 Canvas before,shifted,smaller;
 const at1::ui_layout::Commands defaults{17,0.5,16.5}, moved{17,1.5,17.5}, reduced{12,0.5,16.5};
 assert(prepare(source,80,before,defaults));
 assert(prepare(source,80,shifted,moved));
 assert(prepare(source,80,smaller,reduced));
 assert(before.width==91 && before.height==23 && before.raster_scale==4);
 for(int y=0;y<92;++y)for(int x=0;x<364;++x) {
  const auto pixel=before.rgba[y*364+x];
  assert((pixel>>24)<=128);
  if(pixel>>24)assert(x>=2 && x<362 && y>=2 && y<90);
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
  assert(!prepare(source,80,c,profile) && c.width==99);
 std::cout<<"PASS command preparation, margins, alpha and unchanged fallback\n";
}

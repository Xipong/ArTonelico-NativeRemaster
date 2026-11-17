#include "at1_battle_names.hpp"
#include <cassert>
#include <iostream>
struct Glyph {int y=-16;unsigned width=16,height=16;std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(256,255);};
int main(){
 Glyph glyph;auto lookup=[&](char32_t)->const Glyph*{return &glyph;};
 for(unsigned i=0;i<8;++i){
  at1::native_ui::Canvas out;assert(at1::battle_names::render(i,lookup,out));
  assert(out.width==64&&out.height==18&&out.raster_scale==4&&at1::native_ui::valid(out));
  // Body remains at the same center as the old 4px-padded profile. Only rim
  // grows; this derives the position without using production padding constants.
  const int bw=int(at1::battle_names::names[i].size())*20-4;
  const int sw=(bw*13+23)/24,sh=(16*13+23)/24;
  const int x=(256-sw)/2,y=(72-sh)/2;
  assert(out.rgba[(y+3)*256+x+3]==0x80ffffffu);
  assert(out.rgba[(y-7)*256+x+3]==0x80323232u);
  assert(out.rgba[(y-8)*256+x+3]==0);
  bool white=false,edge=false;
  for(int row=0;row<72;++row)for(int col=0;col<256;++col){
   const auto p=out.rgba[row*256+col],a=p>>24;
   if(!a)continue;
   const auto r=p&255,g=(p>>8)&255,b=(p>>16)&255;
   assert(r==g&&g==b&&r>=50&&a<=128);
   assert(col>=4&&col<252&&row>=2&&row<70);
   white|=r==255;edge|=r==50;
  }
  assert(white&&edge);
 }
 at1::native_ui::Canvas before;before.width=42;before.rgba={123};
 glyph.width=384;glyph.height=384;glyph.alpha.assign(384*384,255);
 assert(!at1::battle_names::render(0,lookup,before));
 assert(before.width==42&&before.rgba==std::vector<std::uint32_t>{123});
 std::cout<<"PASS source-neutral battle palette, 7/4 rim, unchanged body centers, eight names, bounds/atomic fallback\n";
}

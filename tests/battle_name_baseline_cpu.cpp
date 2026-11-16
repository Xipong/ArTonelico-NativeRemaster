#include "at1_battle_names.hpp"
#include <cassert>
#include <iostream>
struct Glyph {int y=-16;unsigned width=16,height=16;std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(256,255);};
int main(){
 Glyph normal,descender;descender.height=32;descender.alpha.assign(16*32,255);
 auto lookup=[&](char32_t c)->const Glyph*{return c==U'р'?&descender:&normal;};
 int common_top=-1;
 for(unsigned index=0;index<8;++index){
  at1::native_ui::Canvas c;assert(at1::battle_names::render(index,lookup,c));
  assert(c.width==64&&c.height==18&&c.raster_scale==4&&at1::native_ui::valid(c));
  int top=72,bottom=-1;
  for(int y=0;y<72;++y)for(int x=0;x<256;++x)if(c.rgba[y*256+x]>>24){
   top=std::min(top,y);bottom=std::max(bottom,y);assert(x>=4&&x<252&&y>=2&&y<70);
  }
  assert(bottom>=top);
  if(common_top<0)common_top=top;
  assert(top==common_top); // identical font ascenders must not move with descenders elsewhere in the name
 }
 at1::native_ui::Canvas out;out.width=42;out.rgba={123};
 auto missing=[&](char32_t c)->const Glyph*{return c==U'ф'?nullptr:&normal;};
 assert(!at1::battle_names::render(2,missing,out));assert(out.width==42&&out.rgba[0]==123);
 descender.y=-384; // individually bounded glyph, unusable common family envelope
 assert(!at1::battle_names::render(2,lookup,out));assert(out.width==42&&out.rgba[0]==123);
 descender.y=-16;descender.alpha.clear();
 assert(!at1::battle_names::render(0,lookup,out));assert(out.width==42&&out.rgba[0]==123);
 assert(!at1::battle_names::render(8,lookup,out));
 std::cout<<"PASS eight battle names share baseline; bounds, missing family glyph, oversized envelope, atomic fallback\n";
}

#include "at1_battle_names.hpp"
#include <cassert>
#include <iostream>
struct Glyph { int y=-24; unsigned width=16,height=28; std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(16*28,255); };
int main(){
 Glyph g;
 auto lookup=[&](char32_t)->const Glyph*{return &g;};
 for(unsigned i=0;i<8;++i){at1::native_ui::Canvas out;assert(at1::battle_names::render(i,lookup,out));assert(out.width==64&&out.height==18&&out.raster_scale==4&&out.rgba.size()==256*72);bool any=false;for(unsigned y=0;y<72;++y)for(unsigned x=0;x<256;++x){const auto a=out.rgba[y*256+x]>>24;assert(a<=128);if(a){any=true;assert(x>=4&&x<252&&y>=2&&y<70);}}assert(any);}
 const at1::ui_layout::Names defaults{14,0.25,5.0,1.75,50};
 const auto extent=[](const at1::native_ui::Canvas &value) {
  assert(value.width==64 && value.height==18 && value.raster_scale==4);
  int left=256,right=-1,top=72,bottom=-1;
  for(int y=0;y<72;++y)for(int x=0;x<256;++x)if(value.rgba[y*256+x]>>24) {
   left=std::min(left,x);right=std::max(right,x);top=std::min(top,y);bottom=std::max(bottom,y);
  }
  return std::array{right-left+1,bottom-top+1};
 };
 at1::native_ui::Canvas standard,changed;
 assert(at1::battle_names::render(0,lookup,standard,defaults));
 auto profile=defaults;profile.font_px=12;
 assert(at1::battle_names::render(0,lookup,changed,profile));
 assert(extent(changed)[0]<extent(standard)[0] && extent(changed)[1]<extent(standard)[1]);
 profile=defaults;profile.tracking_px=1.0;
 assert(at1::battle_names::render(0,lookup,changed,profile));
 assert(extent(changed)[0]>extent(standard)[0] && extent(changed)[1]==extent(standard)[1]);
 profile=defaults;profile.rim_px=0;
 assert(at1::battle_names::render(0,lookup,changed,profile));
 for(auto pixel:changed.rgba)if(pixel>>24)assert((pixel&0xffffffu)==0xffffffu);
 profile=defaults;profile.outline_gray=100;
 assert(at1::battle_names::render(0,lookup,changed,profile));
 assert(std::find(changed.rgba.begin(),changed.rgba.end(),0x80646464u)!=changed.rgba.end());
 std::array<std::u32string_view,8> words;std::copy(std::begin(at1::battle_names::names),std::end(at1::battle_names::names),words.begin());
 words[0]=U"A A";
 assert(at1::battle_names::render(0,words,lookup,standard,defaults));
 profile=defaults;profile.space_px=8;
 assert(at1::battle_names::render(0,words,lookup,changed,profile));
 assert(extent(changed)[0]>extent(standard)[0] && extent(changed)[1]==extent(standard)[1]);
 at1::native_ui::Canvas out;out.width=42;out.rgba={123};
 auto untouched=[&](){assert(out.width==42&&out.rgba==std::vector<std::uint32_t>{123});};
 assert(!at1::battle_names::render(8,lookup,out));untouched();
 assert(!at1::battle_names::render(10,lookup,out));untouched();
 auto missing=[](char32_t)->const Glyph*{return nullptr;};assert(!at1::battle_names::render(0,missing,out));untouched();
 profile=defaults;profile.tracking_px=-0.25;assert(!at1::battle_names::render(0,lookup,out,profile));untouched();
 profile=defaults;profile.rim_px=0.1;assert(!at1::battle_names::render(0,lookup,out,profile));untouched();
 profile=defaults;profile.outline_gray=256;assert(!at1::battle_names::render(0,lookup,out,profile));untouched();
 g.alpha.clear();assert(!at1::battle_names::render(0,lookup,out));untouched();
 g.width=384;g.alpha.assign(g.width*g.height,255);assert(!at1::battle_names::render(7,lookup,out));untouched();
 g.width=0;assert(!at1::battle_names::render(0,lookup,out));untouched();
 std::cout<<"battle names:8captions,bounds,GSalpha,invalidindex,missingglyph,invalidmask,oversize,zero-size PASS\n";
}

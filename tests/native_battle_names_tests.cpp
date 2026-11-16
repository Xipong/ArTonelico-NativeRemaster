#include "at1_battle_names.hpp"
#include <cassert>
#include <iostream>
struct Glyph { int y=-24; unsigned width=16,height=28; std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(16*28,255); };
int main(){
 Glyph g;
 auto lookup=[&](char32_t)->const Glyph*{return &g;};
 for(unsigned i=0;i<8;++i){at1::native_ui::Canvas out;assert(at1::battle_names::render(i,lookup,out));assert(out.width==64&&out.height==18&&out.raster_scale==4&&out.rgba.size()==256*72);bool any=false;for(unsigned y=0;y<72;++y)for(unsigned x=0;x<256;++x){const auto a=out.rgba[y*256+x]>>24;assert(a<=128);if(a){any=true;assert(x>=4&&x<252&&y>=2&&y<70);}}assert(any);}
 at1::native_ui::Canvas out;out.width=42;out.rgba={123};
 auto untouched=[&](){assert(out.width==42&&out.rgba==std::vector<std::uint32_t>{123});};
 assert(!at1::battle_names::render(8,lookup,out));untouched();
 assert(!at1::battle_names::render(10,lookup,out));untouched();
 auto missing=[](char32_t)->const Glyph*{return nullptr;};assert(!at1::battle_names::render(0,missing,out));untouched();
 g.alpha.clear();assert(!at1::battle_names::render(0,lookup,out));untouched();
 g.width=384;g.alpha.assign(g.width*g.height,255);assert(!at1::battle_names::render(7,lookup,out));untouched();
 g.width=0;assert(!at1::battle_names::render(0,lookup,out));untouched();
 std::cout<<"battle names:8captions,bounds,GSalpha,invalidindex,missingglyph,invalidmask,oversize,zero-size PASS\n";
}

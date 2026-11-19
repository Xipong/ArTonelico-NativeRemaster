#include "at1_battle_names.hpp"
#include <cassert>
#include <array>
#include <random>
#include <iostream>
struct PaletteGlyph {int y=-16;unsigned width=16,height=16;std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(256,255);};
void palette_tests(){
 PaletteGlyph glyph;auto lookup=[&](char32_t)->const PaletteGlyph*{return &glyph;};
 for(unsigned i=0;i<8;++i){
  at1::native_ui::Canvas out;assert(at1::battle_names::render(i,lookup,out));
  assert(out.width==64&&out.height==18&&out.raster_scale==4&&at1::native_ui::valid(out));
  // The upright body stays centered inside its neutral rim.
  const int bw=int(at1::battle_names::names[i].size())*17-1;
  const int sw=2*((bw*7+23)/24),sh=2*((16*7+23)/24);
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
 std::cout<<"PASS source-neutral battle palette, 7/4 rim, centered em14 body, eight names, bounds/atomic fallback\n";
}


struct Glyph { int y=-42; unsigned width=20,height=42;std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(840,255); };
int main(){
 palette_tests();
 using namespace at1::battle_names;
 // Independently integrate source coverage at 2x logical density, including
 // partial terminal cells. Output replica pairs must be identical, not dither.
 std::mt19937 rng(7);
 for(int run=0;run<100;++run){int w=1+rng()%80,h=1+rng()%70;std::vector<std::uint8_t> b(w*h);for(auto &a:b)a=rng()%256;
  for(int y=0;y<2*((h*7+23)/24);y+=2)for(int x=0;x<2*((w*7+23)/24);x+=2){
   unsigned sum=0;for(int yy=0;yy<h;++yy)for(int xx=0;xx<w;++xx){
    int wx=std::max(0,std::min((x/2+1)*24,(xx+1)*7)-std::max(x/2*24,xx*7));
    int wy=std::max(0,std::min((y/2+1)*24,(yy+1)*7)-std::max(y/2*24,yy*7));sum+=wx*wy*b[yy*w+xx];}
   auto expected=(sum+288)/576;for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx)assert(detail::sample(b,w,h,x+dx,y+dy)==expected);
  }
 }
 Glyph g;auto lookup=[&](char32_t)->const Glyph*{return &g;};
 at1::native_ui::Canvas out;
 std::array<std::u32string_view,8> captions;std::copy(std::begin(names),std::end(names),captions.begin());
 int first_y=-1;
 for(unsigned i=0;i<8;++i){assert(render(i,captions,lookup,out));assert(at1::native_ui::valid(out));assert(out.width==64 && out.height==18 && out.raster_scale==4);
  int miny=72,maxy=-1;for(unsigned y=0;y<72;++y)for(unsigned x=0;x<256;++x){auto p=out.rgba[y*256+x];assert((p>>24)<=128);if(p>>24){assert(x>0&&x<255&&y>0&&y<71);miny=std::min(miny,int(y));maxy=std::max(maxy,int(y));assert((p&255)==((p>>8)&255)&&((p>>8)&255)==((p>>16)&255));}}
  assert(maxy>miny);if(first_y<0)first_y=miny;else assert(first_y==miny);
 }
 captions[0]=U"Новая Орика";assert(render(0,captions,lookup,out)); // editable captions, no fixed bitmap substitution
 auto previous=out.rgba;assert(!render(10,captions,lookup,out));assert(out.rgba==previous);
 assert(!render(0,captions,[](char32_t)->const Glyph*{return nullptr;},out));assert(out.rgba==previous);
 g.alpha.pop_back();assert(!render(0,captions,lookup,out));assert(out.rgba==previous);
 g.alpha.push_back(255);captions[0]=U"";assert(!render(0,captions,lookup,out));assert(out.rgba==previous);
 captions[0]=U"Очень очень очень очень очень длинное имя";assert(!render(0,captions,lookup,out));assert(out.rgba==previous);
}

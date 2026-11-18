#include "at1_battle_commands.hpp"
#include "centered_reference.hpp"
#include <cassert>
#include <iostream>
using Canvas=at1::native_ui::Canvas;
int main(){
 for(unsigned index=0;index<10;++index)for(int sw:{1,2,3,17,50,201,400,507,508})for(int sh:{1,37,124}){
  auto render=[&](std::u32string_view text,Canvas&c){
   assert(text==at1::battle_commands::captions[index]);c.width=136;c.height=40;c.raster_scale=4;c.rgba.assign(544*160,0);
   for(int y=0;y<sh;++y)for(int x=0;x<sw;++x){
    unsigned a=(x==0||y==0||x==sw-1||y==sh-1)?128:unsigned((x*13+y*17)%129);
    c.rgba[(y+4)*544+x+4]=(a<<24)|unsigned((x*37+y*59)&0xffffff);
   }return true;
  };
  Canvas now,old;assert(at1::battle_commands::prepare(index,render,now));
  assert(at1::battle_commands_centered_reference::prepare(index,render,old));
  assert(now.width==91&&now.height==23&&now.raster_scale==4&&at1::native_ui::valid(now));
  const int w=(sw*17+23)/24,shift=(364-w)/2-2;
  for(int y=0;y<92;++y)for(int x=0;x<364;++x){
   const auto expected=x+shift<364?old.rgba[y*364+x+shift]:0;
   assert(now.rgba[y*364+x]==expected);
   if(now.rgba[y*364+x]>>24)assert(x>=2&&x<362&&y>=2&&y<90);
  }
 }
 Canvas out;out.width=42;out.rgba={123};
 auto oversized=[](std::u32string_view,Canvas&c){c.width=136;c.height=40;c.raster_scale=4;c.rgba.assign(544*160,0);for(int x=0;x<535;++x)c.rgba[4*544+x+4]=0x80ffffff;return true;};
 assert(!at1::battle_commands::prepare(0,oversized,out));assert(out.width==42&&out.rgba==std::vector<std::uint32_t>{123});
 auto missing=[](std::u32string_view,Canvas&){return false;};
 assert(!at1::battle_commands::prepare(0,missing,out));assert(!at1::battle_commands::prepare(10,missing,out));
 std::cout<<"PASS ten command slots, exact X-only translation over270 cases, all RGBA/Y/scale unchanged, bounds/fallback\n";
}

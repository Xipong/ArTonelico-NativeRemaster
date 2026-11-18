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
 std::cout<<"PASS command preparation, margins, alpha and unchanged fallback\n";
}

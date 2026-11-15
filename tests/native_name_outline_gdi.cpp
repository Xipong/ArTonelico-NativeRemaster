// The runner emits the exact production outline_fits predicate into an owned
// header. Real GDI tiles/advances exercise it; no renderer or game is launched.
#include "at1_font_raster.hpp"
#include <cstdio>
#include <algorithm>
using namespace ps2::at1_text;
namespace at1_text=ps2::at1_text;
#include "outline_predicate.hpp"
int wmain(int argc,wchar_t **argv){
 if(argc!=2)return 2;
 NativeFontConfig f;f.file=argv[1];f.face="Rounded Mplus 1c Medium";f.weight=500;f.em=20;f.baseline=19;f.proportional=true;
 const std::u32string names[]={U"Лайнер",U"Орика",U"Миша",U"Джек",U"Круше",U"Радольф",U"Аятанэ",U"Клэр",U"Шурелия",U"Леард"};
 bool all=true;unsigned id=0;
 for(const auto &name:names){unsigned pen=0,minx=10000,miny=10000,maxx=0,maxy=0;bool fit=true;
  for(auto ch:name){Tile t;NativeGlyphMetrics m;std::string why;
   if(!font_backend::rasterize(ch,f,t,why,&m,1)){std::fprintf(stderr,"raster failure: %s\n",why.c_str());return 3;}
   if(!outline_fits(t,pen))fit=false;
   for(unsigned y=0;y<24;++y)for(unsigned x=0;x<24;++x)if((t[y*12+x/2]>>((x%2)*4))&15){
    minx=std::min(minx,pen+x);miny=std::min(miny,y);maxx=std::max(maxx,pen+x);maxy=std::max(maxy,y);
   }
   pen+=unsigned(m.advance);
  }
  all=all&&fit;std::printf("name_id=%u pen=%u ink=%u,%u..%u,%u outline_fits=%d\n",++id,pen,minx,miny,maxx,maxy,fit?1:0);
 }
 return all?0:4;
}

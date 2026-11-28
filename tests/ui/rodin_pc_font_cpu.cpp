#include "../../native/at1_text_renderer.hpp"
#include "at1_rodin_pc_font.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <random>
#include <vector>
struct Dense {int x{},y{},advance=6144;unsigned width{},height{};std::vector<std::uint8_t> alpha;};
using at1::native_ui::Glyph;
std::vector<Glyph> catalog_glyphs;
std::vector<unsigned> catalog_scalars;
bool catalog_raster(char32_t scalar,Glyph &out) {
    const auto it=std::find(catalog_scalars.begin(),catalog_scalars.end(),unsigned(scalar));
    if(it==catalog_scalars.end())return false;
    out=catalog_glyphs[std::size_t(it-catalog_scalars.begin())];return true;
}
Glyph oracle(const Dense &g) {
    Glyph out;out.advance=g.width?(int(g.width)*5+23)/24+2:7;
    const int left=48,top=456+g.y*5;
    // Independent destination-driven lattice enumeration, not rectangle
    // intersection/splatting used by the production converter.
    for(int y=0;y<24;++y)for(int x=0;x<24;++x){
        unsigned sum=0;
        for(int iy=y*24;iy<(y+1)*24;++iy)for(int ix=x*24;ix<(x+1)*24;++ix){
            if(ix<left||iy<top||ix>=left+int(g.width)*5||iy>=top+int(g.height)*5)continue;
            sum+=g.alpha[std::size_t((iy-top)/5)*g.width+(ix-left)/5];
        }
        out.alpha4[y*12+x/2]|=std::uint8_t(((sum*15+73440)/146880)<<((x&1)*4));
    }
    return out;
}
void high_check(const Dense &g,const Glyph &low) {
    Glyph high;assert(at1::rodin_pc_font::convert_high(g,high));
    assert(high.high && high.advance==low.advance && high.alpha4==low.alpha4);
    const int left=192,top=1824+g.y*20;
    // Independent destination-cell lattice oracle on 96 distributed positions.
    for(unsigned n=0;n<96;++n){const unsigned x=(n*29+7)%96,y=(n*47+n/3)%96;unsigned sum=0;
        for(int iy=int(y)*24;iy<int(y+1)*24;++iy)for(int ix=int(x)*24;ix<int(x+1)*24;++ix)
            if(ix>=left && iy>=top && ix<left+int(g.width)*20 && iy<top+int(g.height)*20)
                sum+=g.alpha[std::size_t((iy-top)/20)*g.width+(ix-left)/20];
        const unsigned expected=(sum*15+73440)/146880;
        assert((((*high.high)[y*48+x/2]>>((x&1)*4))&15)==expected);
    }
}
void check(const Dense &g){Glyph actual;assert(at1::rodin_pc_font::convert(g,actual));const auto expected=oracle(g);assert(actual.advance==expected.advance&&actual.alpha4==expected.alpha4);high_check(g,actual);}
int main(int argc,char **argv){
    std::mt19937 rng(24520);unsigned tested=0;
    for(int i=0;i<180;++i){Dense g;g.x=-9+int(rng()%90);g.y=-91+int(rng()%83);g.width=1+rng()%22;g.height=1+rng()%24;g.advance=1024+rng()%5500;g.alpha.resize(g.width*g.height);for(auto&a:g.alpha)a=std::uint8_t(rng());g.alpha[0]=255;check(g);++tested;}
    Dense space;space.advance=2120;check(space);
    // PC proportional layout intentionally ignores valid source X/advance.
    Dense bearing; bearing.width=30; bearing.height=36; bearing.y=-72;
    bearing.alpha.assign(1080,255); Glyph normalized;
    assert(at1::rodin_pc_font::convert(bearing,normalized));
    for(int x : {-192,-7,0,24,192}) {
        bearing.x=x; bearing.advance=128;
        Glyph alternate; assert(at1::rodin_pc_font::convert(bearing,alternate));
        assert(alternate.advance==normalized.advance&&alternate.alpha4==normalized.alpha4);
    }
    Dense bad;bad.x=0;bad.y=-20;bad.width=8;bad.height=8;bad.alpha.assign(64,255);
    for(int why=0;why<11;++why){auto g=bad;if(why==0)g.x=-193;if(why==1)g.y=-92;if(why==2)g.x=193;if(why==3)g.y=20;if(why==4)g.width=193;if(why==5)g.alpha.pop_back();if(why==6)g.advance=0;if(why==7)g.advance=192*64+1;if(why==8){g.width=107;g.alpha.assign(g.width*g.height,255);}if(why==9)g.height=0;if(why==10)std::fill(g.alpha.begin(),g.alpha.end(),0);Glyph out;out.advance=42;out.alpha4.fill(0xab);const auto old=out;assert(!at1::rodin_pc_font::convert(g,out));assert(out.advance==old.advance&&out.alpha4==old.alpha4);assert(!at1::rodin_pc_font::convert_high(g,out));assert(out.advance==old.advance&&out.alpha4==old.alpha4&&!out.high);}
    if(argc>1){
        std::ifstream f(argv[1],std::ios::binary);assert(f);std::vector<std::uint8_t>b((std::istreambuf_iterator<char>(f)),{});assert(b.size()>132);std::size_t p=116;
        const auto word=[&](){assert(p+4<=b.size());auto n=std::uint32_t(b[p])|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);p+=4;return n;};
        assert(word()==24);word();word();assert(word()==161);
        for(unsigned i=0;i<161;++i){const auto scalar=word();Dense g;g.x=std::int32_t(word());g.y=std::int32_t(word());g.advance=std::int32_t(word());g.width=word();g.height=word();const auto n=word();assert(n==g.width*g.height&&p+n<=b.size());g.alpha.assign(b.begin()+p,b.begin()+p+n);p+=n;check(g);Glyph out;assert(at1::rodin_pc_font::convert(g,out));if(scalar!=32)assert(std::any_of(out.alpha4.begin(),out.alpha4.end(),[](auto a){return a!=0;}));assert(at1::rodin_pc_font::convert_high(g,out));catalog_glyphs.push_back(out);catalog_scalars.push_back(scalar);++tested;}
    }
    if(!catalog_glyphs.empty()) {
        namespace ui=at1::native_ui;
        ui::Canvas c{179,52,432,268,{},4};c.glyph_mode=true;
        const std::u32string rows[]={U"Настройки ПК",U"Разрешение: 3840 x 2160",U"Полный экран: Вкл.",
            U"Частота кадров: 240",U"Курсор: Авто",U"Масштаб: 6",U"Применить",U"Назад"};
        for(unsigned i=0;i<8;++i)assert(at1::text_renderer::line(rows[i],12,6+i*28,catalog_raster,c.glyphs));
        assert(ui::direct_high_coverage(c));
        c.glyphs[1].x=c.glyphs[0].x;assert(!ui::direct_high_coverage(c));
    }
    std::cout<<tested<<" exact isotropic Rodin tile cases; empty space/11 atomic rejection cases PASS\n";
}

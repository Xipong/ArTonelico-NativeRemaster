#include "../native/at1_native_ui.hpp"
#include <cassert>
#include <iostream>
#include <string>
namespace ui=at1::native_ui;
bool font(char32_t scalar,ui::Glyph &out) {
    if(scalar==U'!')return false;
    out.advance=int(scalar); // each scalar explicitly supplies a legal font metric
    out.alpha4.fill(0xff);
    return true;
}
int main() {
    // The real PC-page consumer uses line() to create quads in the 432px canvas.
    // 60 narrow glyphs at advance6 fit. Old per-glyph rounding refused this row:
    // 200+59*round(6*14/24)=436, versus new round(200+59*3.5)=407.
    std::vector<ui::Quad> quads;
    assert(ui::line(std::u32string(60,char32_t(6)),200,32,font,quads));
    assert(quads.size()==60 && quads.front().x==200 && quads.back().x==407);
    assert(quads.back().x+14<=432);
    for(unsigned i=0;i<quads.size();++i)assert(quads[i].x==200+int((i*84+12)/24));
    // Every possible accepted metric, across multiple fractional residues.
    unsigned checks=0;
    for(int advance=1;advance<=24;++advance){
        quads.clear();const int step=std::max(24,advance*14);
        assert(ui::line(std::u32string(20,char32_t(advance)),12,6,font,quads));
        for(unsigned i=0;i<quads.size();++i){
            assert(quads[i].x==12+int((i*step+12)/24));
            assert(quads[i].y==6 && quads[i].size==14);
            const int error=(quads[i].x-12)*24-int(i)*step;
            assert(error>=-11 && error<=12); // no accumulation with line length
            ++checks;
        }
    }
    quads.clear();std::u32string mixed;int pen=0;
    for(int i=0;i<30;++i)mixed+=char32_t(3+i%19);
    assert(ui::line(mixed,12,20,font,quads));
    for(unsigned i=0;i<mixed.size();++i){assert(quads[i].x==12+(pen+12)/24);pen+=std::max(24,int(mixed[i])*14);}
    // Independent rows share the exact requested anchor, not a retained residue.
    assert(ui::line(std::u32string(3,char32_t(6)),12,48,font,quads));
    assert(quads[30].x==12 && quads[31].x==16 && quads[32].x==19);
    // Integer advances retain original positions; missing/overflowing rows are
    // still atomic refusals and leave the previous page quads untouched.
    const auto count=quads.size();
    assert(!ui::line(U"!",12,6,font,quads) && quads.size()==count);
    assert(!ui::line(std::u32string(4,char32_t(24)),400,6,font,quads) && quads.size()==count);
    assert(!ui::line(std::u32string(61,char32_t(6)),0,0,font,quads) && quads.size()==count);
    assert(!ui::line(std::u32string(1,char32_t(0)),12,6,font,quads) && quads.size()==count);
    std::cout<<"PASS native PC pen: "<<checks<<" metric positions, bounded absolute rounding, fitting row, anchors, atomic fallback\n";
}

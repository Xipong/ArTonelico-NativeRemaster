#include "../../native/at1_text_renderer.hpp"
#include "../../native/at1_native_ui.hpp"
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
    // The real PC-page consumer uses at1::text_renderer::line() to create quads in the logical canvas.
    // 60 narrow glyphs at advance 6 fit: the last origin is 406.5, not
    // 436 (rounding every advance) or 407 (rounding the final origin).
    std::vector<ui::Quad> quads;
    assert(at1::text_renderer::line(std::u32string(60,char32_t(6)),200,32,font,quads));
    assert(quads.size()==60 && quads.back().x==406 && quads.back().fraction24==12);
    assert(ui::right24(quads.back())<=432*24);
    for(int i=0;i<60;++i)assert(ui::origin24(quads[i])==200*24+i*84);
    // Every possible accepted metric, across multiple fractional residues.
    unsigned checks=0;
    for(int advance=1;advance<=24;++advance){
        quads.clear();const int step=std::max(24,advance*14);
        assert(at1::text_renderer::line(std::u32string(20,char32_t(advance)),12,6,font,quads));
        assert(quads.size()==20);
        for(int i=0;i<20;++i){
            const int origin=12*24+i*step;
            assert(quads[i].x==origin/24 && quads[i].fraction24==unsigned(origin%24));
            assert(quads[i].y==6 && quads[i].size==14);
            ++checks;
        }
    }
    quads.clear();std::u32string mixed;int pen=0;
    for(int i=0;i<30;++i)mixed+=char32_t(3+i%19);
    assert(at1::text_renderer::line(mixed,12,20,font,quads));
    assert(quads.size()==mixed.size());
    for(unsigned i=0;i<mixed.size();++i){assert(ui::origin24(quads[i])==12*24+pen);pen+=std::max(24,int(mixed[i])*14);}
    // Independent rows share the exact requested anchor, not a retained residue.
    assert(at1::text_renderer::line(std::u32string(3,char32_t(6)),12,48,font,quads));
    assert(quads.size()==33);
    for(int i=0;i<3;++i)assert(ui::origin24(quads[30+i])==12*24+i*84);
    // Integer advances retain original positions; missing/overflowing rows are
    // still atomic refusals and leave the previous page quads untouched.
    const auto count=quads.size();
    assert(!at1::text_renderer::line(U"!",12,6,font,quads) && quads.size()==count);
    assert(!at1::text_renderer::line(std::u32string(4,char32_t(24)),608,6,font,quads) && quads.size()==count);
    assert(!at1::text_renderer::line(std::u32string(61,char32_t(6)),0,0,font,quads) && quads.size()==count);
    assert(!at1::text_renderer::line(std::u32string(1,char32_t(0)),12,6,font,quads) && quads.size()==count);
    std::cout<<"PASS native PC pen: "<<checks<<" exact fixed24 metric positions, fitting row, anchors, atomic fallback\n";
}

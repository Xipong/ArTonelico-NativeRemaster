#include "at1_native_ui.hpp"
#include <iostream>
#include <stdexcept>
#include <random>
int main() {
    namespace ui=at1::native_ui;
    unsigned checks=0;
    auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("atlas check "+std::to_string(checks));};
    try {
        std::mt19937 random(1447);
        for(unsigned density:{1u,2u,4u}) for(unsigned n=0;n<30;++n) {
            ui::Canvas c{0,0,48,40,{},density}; c.glyph_mode=true;c.glyph_opacity=n*128/29;
            for(unsigned i=0;i<n;++i) {
                ui::Quad q; q.x=random()%35;q.y=random()%27;
                for(auto &v:q.glyph.alpha4)v=std::uint8_t(random());
                if(i%3==1)q.glyph=c.glyphs[0].glyph;
                c.glyphs.push_back(q);
            }
            std::vector<unsigned> words; check(ui::make_glyph_stream(c,words));
            ui::Canvas dense{0,0,48,40,std::vector<unsigned>(48*40*density*density),density};
            check(ui::paint(c.glyphs,c.glyph_opacity,dense));
            // Independent transport decoder checked against pre-existing CPU
            // painter. at() bounds checks every published offset/reference.
            for(unsigned y=0;y<40*density;++y) for(unsigned x=0;x<48*density;++x) {
                auto tile=4+((y/density/16)*words.at(0)+x/density/16)*2;
                unsigned alpha=0;
                for(unsigned i=0;i<words.at(tile+1);++i) {
                    auto q=words.at(1)+words.at(words.at(tile)+i)*3;
                    auto ox=words.at(q)*density,oy=words.at(q+1)*density;
                    if(x<ox||y<oy||x>=ox+14*density||y>=oy+14*density)continue;
                    auto sx=(x-ox)*24/(14*density),sy=(y-oy)*24/(14*density);
                    auto index=sy*24+sx;
                    auto a=(words.at(words.at(2)+words.at(q+2)*72+index/8)>>(index%8*4))&15;
                    alpha=std::max(alpha,a*words.at(3)/15);
                }
                check(dense.rgba[y*48*density+x]==(alpha?0xffffffu|(alpha<<24):0));
            }
        }
        ui::Canvas c{0,0,432,268,{},2};c.glyph_mode=true;c.glyphs.resize(540);
        std::vector<unsigned> words;check(ui::make_glyph_stream(c,words));
        check(words.size()-words[2]==72); // 540 repeated glyphs share one tile
        const auto preserved=words;
        c.glyphs.push_back({});check(!ui::make_glyph_stream(c,words)&&words==preserved);c.glyphs.pop_back();
        for(int bad:{-1,419,2147483647}) {c.glyphs[0].x=bad;check(!ui::make_glyph_stream(c,words)&&words==preserved);}
        c.glyphs[0].x=0;c.glyph_opacity=129;check(!ui::make_glyph_stream(c,words)&&words==preserved);
        c.glyph_opacity=128;c.rgba.push_back(0);check(!ui::make_glyph_stream(c,words)&&words==preserved);
        c.rgba.clear();c.glyph_mode=false;check(!ui::make_glyph_stream(c,words)&&words==preserved);
        std::cout<<"{\"checks\":"<<checks<<",\"gpu_executed\":false}\n";
    } catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}

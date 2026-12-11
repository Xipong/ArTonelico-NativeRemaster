#include "../../native/at1_text_renderer.hpp"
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
        bool direct=true;
        for(unsigned density:{1u,2u,4u}) for(unsigned n=0;n<30;++n) {
            ui::Canvas c{0,0,48,40,{},density}; c.glyph_mode=true;c.glyph_opacity=n*128/29;
            for(unsigned i=0;i<n;++i) {
                ui::Quad q; q.x=random()%34;q.y=random()%27;q.fraction24=random()%24;
                for(auto &v:q.glyph.alpha4)v=std::uint8_t(random());
                if(i%3==1)q.glyph=c.glyphs[0].glyph;
                c.glyphs.push_back(q);
            }
            std::vector<unsigned> words; check(ui::make_glyph_stream(c,words,direct));
            check(!direct);
            ui::Canvas dense{0,0,48,40,std::vector<unsigned>(48*40*density*density),density};
            check(at1::text_renderer::paint(c.glyphs,c.glyph_opacity,dense));
            // Independent transport decoder checked against pre-existing CPU
            // painter. at() bounds checks every published offset/reference.
            for(unsigned y=0;y<40*density;++y) for(unsigned x=0;x<48*density;++x) {
                auto tile=4+((y/density/16)*words.at(0)+x/density/16)*2;
                unsigned alpha=0;
                for(unsigned i=0;i<words.at(tile+1);++i) {
                    auto q=words.at(1)+words.at(words.at(tile)+i)*3;
                    auto ox=words.at(q)*density,oy=words.at(q+1)*density;
                    if(x*24<ox||y*24<oy||x*24>=ox+14*24*density||y*24>=oy+14*24*density)continue;
                    auto sx=(x*24-ox)*24/(14*24*density),sy=(y*24-oy)*24/(14*24*density);
                    auto index=sy*24+sx;
                    auto a=(words.at(words.at(2)+words.at(q+2)*72+index/8)>>(index%8*4))&15;
                    alpha=std::max(alpha,a*words.at(3)/15);
                }
                check(dense.rgba[y*48*density+x]==(alpha?0xffffffu|(alpha<<24):0));
            }
        }
        // A 14px glyph can straddle four bins. Compare the selected coverage
        // mode to a whole-page overlap oracle using full and empty tiles.
        auto tile=std::make_shared<ui::HighGlyph>();
        tile->fill(0xff);
        auto blank=std::make_shared<ui::HighGlyph>();
        ui::Canvas page{0,0,432,342,{},4};
        page.glyph_mode=true;
        std::vector<unsigned> stream;
        for(unsigned n=0;n<80;++n) {
            page.glyphs.clear();
            bool disjoint=true;
            const unsigned count=n==0?540:2+random()%90;
            for(unsigned i=0;i<count;++i) {
                ui::Quad q;
                q.x=n?random()%418:i%27*16+1;
                q.y=n?random()%329:i/27*16+1;
                q.fraction24=random()%24;
                q.glyph.high=i%5?tile:blank;
                if(q.glyph.high==tile)for(const auto &other:page.glyphs)
                    if(other.glyph.high==tile && std::abs(q.y-other.y)<14 &&
                       std::abs(ui::origin24(q)-ui::origin24(other))<14*24)disjoint=false;
                page.glyphs.push_back(q);
            }
            check(ui::make_glyph_stream(page,stream,direct) && direct==disjoint);
        }
        page.glyphs.resize(2);
        for(auto &q:page.glyphs) {q.x=15;q.y=15;q.fraction24=1;q.glyph.high=tile;}
        page.glyphs[1].x+=14;
        check(ui::make_glyph_stream(page,stream,direct) && direct);
        page.glyphs[1].fraction24=0; // overlap by one 24th of a pixel
        check(ui::make_glyph_stream(page,stream,direct) && !direct);
        page.glyphs[1].glyph.high=blank;
        check(ui::make_glyph_stream(page,stream,direct) && direct);
        // Overlapping quads may still have disjoint ink. The two nibble
        // positions in one packed byte are separate source texels.
        auto left=std::make_shared<ui::HighGlyph>();
        auto right=std::make_shared<ui::HighGlyph>();
        (*left)[48*48+24]=0x0f;
        (*right)[48*48+24]=0xf0;
        page.glyphs[0].glyph.high=left;
        page.glyphs[1]=page.glyphs[0];
        page.glyphs[1].glyph.high=right;
        check(ui::make_glyph_stream(page,stream,direct) && direct);
        page.glyphs[1].fraction24=0;
        check(ui::make_glyph_stream(page,stream,direct) && !direct);
        page.glyphs[1].fraction24=1;
        check(ui::make_glyph_stream(page,stream,direct) && direct);
        page.glyphs[1].fraction24=24;
        const auto accepted=stream;
        check(!ui::make_glyph_stream(page,stream,direct) && direct && stream==accepted);
        ui::Canvas c{0,0,432,268,{},2};c.glyph_mode=true;c.glyphs.resize(540);
        std::vector<unsigned> words;check(ui::make_glyph_stream(c,words,direct));
        check(words.size()-words[2]==72); // 540 repeated glyphs share one tile
        const auto preserved=words;
        c.glyphs.push_back({});check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);c.glyphs.pop_back();
        c.glyphs[0].fraction24=24;check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);
        c.glyphs[0].fraction24=1;c.glyphs[0].x=418;
        check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);
        c.glyphs[0].fraction24=0;
        for(int bad:{-1,419,2147483647}) {c.glyphs[0].x=bad;check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);}
        c.glyphs[0].x=0;c.glyph_opacity=129;check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);
        c.glyph_opacity=128;c.rgba.push_back(0);check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);
        c.rgba.clear();c.glyph_mode=false;check(!ui::make_glyph_stream(c,words,direct)&&words==preserved);
        std::cout<<"{\"checks\":"<<checks<<",\"gpu_executed\":false}\n";
    } catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}

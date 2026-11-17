#include "at1_native_ui.hpp"
#include <cassert>
#include <iostream>
int main() {
    namespace ui=at1::native_ui;
    ui::Canvas c{0,0,432,268,{},4};c.glyph_mode=true;
    for(unsigned i=0;i<540;++i) {
        auto tile=std::make_shared<ui::HighGlyph>();
        (*tile)[0]=std::uint8_t(i);(*tile)[1]=std::uint8_t(i>>8);
        ui::Quad q;q.x=int(i%30)*14;q.y=int(i/30)*14;q.glyph.high=tile;
        c.glyphs.push_back(q);
    }
    assert(ui::valid(c));std::vector<unsigned> stream;
    assert(ui::make_glyph_stream(c,stream));
    assert(stream[4]==96 && stream.size()-stream[2]==540*1152 && stream.size()<=700000);
    const auto owned=stream;
    // Low tiles are identical; high content must still deduplicate correctly.
    c.glyphs[1].glyph.high=c.glyphs[0].glyph.high;
    assert(ui::make_glyph_stream(c,stream));assert(stream.size()-stream[2]==539*1152);
    c.glyphs.back().glyph.high.reset();const auto saved=stream;
    assert(!ui::valid(c)&&!ui::make_glyph_stream(c,stream)&&stream==saved);
    c.glyphs.back().glyph.high=c.glyphs.front().glyph.high;
    c.glyphs.push_back(c.glyphs.front());assert(!ui::make_glyph_stream(c,stream)&&stream==saved);
    c.glyphs.clear();assert(owned.size()>600000); // stream retained all owned bytes
    auto tile=std::make_shared<ui::HighGlyph>();tile->fill(0x5a);
    ui::Quad q;q.glyph.high=tile;c.glyphs={q};assert(ui::make_glyph_stream(c,stream));
    const auto payload=stream;tile->fill(0);assert(stream==payload); // no producer pointer alias
    std::cout<<"high atlas family/dedup/ownership/540-glyph memory bound PASS: "<<owned.size()*4<<" bytes\n";
}

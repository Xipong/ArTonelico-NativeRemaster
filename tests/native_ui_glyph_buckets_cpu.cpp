#include "at1_native_ui.hpp"
#include <cassert>
#include <cstdio>
#include <random>
using namespace at1::native_ui;
// Independent former all-tiles/all-quads transport implementation.
inline bool reference_stream(const Canvas &c, std::vector<std::uint32_t> &out) {
    if (!c.glyph_mode || !valid(c)) return false;
    const unsigned columns = (c.width + 15)/16, rows = (c.height + 15)/16;
    const bool high = high_glyphs(c);
    const unsigned header = high ? 5u : 4u;
    std::vector<const Glyph *> atlas;
    std::vector<unsigned> indices;
    for (const auto &q : c.glyphs) {
        // Repeated catalog letters share immutable storage. Check identity
        // before comparing full tiles, so each unique glyph pays that cost once.
        auto it = atlas.end();
        if(high) it=std::find_if(atlas.begin(),atlas.end(),[&](const auto *g){return g->high==q.glyph.high;});
        if(it==atlas.end()) it = std::find_if(atlas.begin(), atlas.end(), [&](const auto *g) {
            return high ? *g->high == *q.glyph.high : g->alpha4 == q.glyph.alpha4;
        });
        indices.push_back(unsigned(it-atlas.begin()));
        if (it == atlas.end()) atlas.push_back(&q.glyph);
    }
    std::vector<std::uint32_t> next(header + columns*rows*2);
    next[0] = columns; next[3] = c.glyph_opacity;
    if(high) next[4] = 96;
    for (unsigned ty=0;ty<rows;++ty) for (unsigned tx=0;tx<columns;++tx) {
        const auto slot = header + (ty*columns+tx)*2;
        next[slot] = unsigned(next.size());
        for (unsigned i=0;i<c.glyphs.size();++i) {
            const auto &q = c.glyphs[i];
            if (unsigned(q.x*24+q.fraction24) < (tx+1)*16*24 && unsigned((q.x+14)*24+q.fraction24) > tx*16*24 &&
                unsigned(q.y) < (ty+1)*16 && unsigned(q.y+14) > ty*16) {
                next.push_back(i); ++next[slot+1];
            }
        }
    }
    next[1] = unsigned(next.size());
    for (unsigned i=0;i<c.glyphs.size();++i) {
        next.push_back(unsigned(c.glyphs[i].x*24+c.glyphs[i].fraction24)); next.push_back(unsigned(c.glyphs[i].y)*24); next.push_back(indices[i]);
    }
    next[2] = unsigned(next.size());
    for (const auto *g : atlas) {
        const auto *bytes = high ? g->high->data() : g->alpha4.data();
        const unsigned size = high ? 96*48 : 24*12;
        for(unsigned i=0;i<size;i+=4)
            next.push_back(unsigned(bytes[i]) | (unsigned(bytes[i+1])<<8) | (unsigned(bytes[i+2])<<16) | (unsigned(bytes[i+3])<<24));
    }
    // Worst case: 540 unique 96px tiles plus bounded tile lists/quad metadata.
    if(next.size()>700000) return false;
    out = std::move(next); return true;
}

int main(){
 std::mt19937 rng(0xB0C);
 for(unsigned trial=0;trial<2000;++trial){
  Canvas c;c.glyph_mode=true;c.width=14+rng()%419;c.height=14+rng()%255;
  c.raster_scale=1;c.glyph_opacity=rng()%129;
  unsigned count=trial<16?trial:(rng()%541);
  auto hi=std::make_shared<HighGlyph>();(*hi)[0]=255;
  for(unsigned i=0;i<count;++i){Quad q;q.x=rng()%(c.width-13);q.y=rng()%(c.height-13);q.fraction24=q.x<int(c.width)-14?rng()%24:0;q.glyph.alpha4[0]=i%255;
   if(trial%2) {q.glyph.high=hi;} c.glyphs.push_back(q);}
  std::vector<unsigned>a{123},b{123};
  assert(make_glyph_stream(c,a)==reference_stream(c,b));assert(a==b);
 }
 // Distinct owners with identical content must retain the first atlas index.
 // All differing bytes deliberately miss the hint samples: collisions are
 // expected and the full comparison must keep unequal tiles separate.
 Canvas collision;collision.glyph_mode=true;collision.width=432;collision.height=268;
 for(unsigned i=0;i<540;++i){Quad q;q.x=i%30*14;q.y=i/30*14;
  auto h=std::make_shared<HighGlyph>();(*h)[9]=i%251;(*h)[10]=i/251;
  q.glyph.high=h;collision.glyphs.push_back(q);}
 auto copy=std::make_shared<HighGlyph>(*collision.glyphs[0].glyph.high);
 collision.glyphs.back().glyph.high=copy;
 for(const auto&q:collision.glyphs)assert(high_glyph_hint(*q.glyph.high)==high_glyph_hint(*copy));
 std::vector<unsigned>a,b;assert(make_glyph_stream(collision,a));assert(reference_stream(collision,b));assert(a==b);
 // A retained owner modified through a mutable alias is not cached across calls.
 (*copy)[11]=123;assert(make_glyph_stream(collision,a));assert(reference_stream(collision,b));assert(a==b);
 Canvas invalid;invalid.glyph_mode=true;invalid.width=20;invalid.height=20;invalid.glyphs.push_back(Quad{-1,0,14,{}});
 std::vector<unsigned> out{123};assert(!make_glyph_stream(invalid,out));assert(out==std::vector<unsigned>{123});
 puts("2000 byte-identical glyph streams + unchanged refusal PASS");
}

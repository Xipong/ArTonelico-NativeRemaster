#include "at1_native_ui.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <random>
using namespace at1::native_ui;
HighInkBounds reference(const HighGlyph& g) {
    HighInkBounds b;
    for(int y=0;y<96;++y)for(int x=0;x<96;++x)
        if((g[y*48+x/2]>>((x&1)*4))&15){
            b.x0=std::min(b.x0,x);b.y0=std::min(b.y0,y);
            b.x1=std::max(b.x1,x+1);b.y1=std::max(b.y1,y+1);
        }
    return b;
}
void check(const HighGlyph& g) {
    auto a=high_ink_bounds(g),b=reference(g);
    assert(a.x0==b.x0&&a.x1==b.x1&&a.y0==b.y0&&a.y1==b.y1);
}
int main(){
    HighGlyph g{};check(g);
    // Every nibble at every edge/interior position; independent empty partner.
    for(int y=0;y<96;++y)for(int x=0;x<96;++x){
        g.fill(0);g[y*48+x/2]=15<<((x&1)*4);check(g);
    }
    std::mt19937 rng(0xA71);
    for(unsigned trial=0;trial<1000;++trial){
        for(auto &v:g)v=(rng()%4)?0:std::uint8_t(rng());
        check(g);
    }
    g.fill(255);check(g);
    // No cross-call cache: reused/mutated storage is measured afresh.
    g.fill(0);g[0]=1;check(g);g[0]=0;g.back()=240;check(g);
    std::printf("10220 exact ink-bound cases PASS\n");
}

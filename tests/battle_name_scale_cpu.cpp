#include "at1_battle_names.hpp"
#include <cassert>
#include <iostream>
#include <random>
struct Glyph {int y=-24; unsigned width=16,height=28; std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(16*28,255);};
int main() {
    std::mt19937 rng(6324); unsigned cases=0;
    for(int bw : {1,2,12,13,14,23,24,25,47,48,49,115,127})
    for(int bh : {1,2,12,13,14,23,24,25,47,48,49,63}) {
        const int cols=(bw*7+23)/24,rows=(bh*7+23)/24;
        std::vector<std::uint8_t> src(bw*bh),transpose(bw*bh);
        std::vector<unsigned> sums(cols*rows);
        for(int y=0;y<bh;++y)for(int x=0;x<bw;++x) {
            const auto a=std::uint8_t(rng());src[y*bw+x]=a;transpose[x*bh+y]=a;
            // Independent source-driven exact area oracle: splat each source
            // pixel's 7x7 microcells onto fixed 24x24 half-logical-pixel cells.
            for(int iy=y*7;iy<(y+1)*7;++iy)
            for(int ix=x*7;ix<(x+1)*7;++ix)sums[(iy/24)*cols+ix/24]+=a;
        }
        for(int y=0;y<2*rows;++y)for(int x=0;x<2*cols;++x) {
            const auto a=at1::battle_names::detail::sample(src,bw,bh,x,y);
            assert(a==(sums[(y/2)*cols+x/2]+288)/576);
            assert(a==at1::battle_names::detail::sample(transpose,bh,bw,y,x));
        }
        ++cases;
    }
    Glyph g; auto lookup=[&](char32_t)->const Glyph*{return &g;};
    for(unsigned i=0;i<8;++i) {
        at1::native_ui::Canvas c;assert(at1::battle_names::render(i,lookup,c));
        assert(at1::native_ui::valid(c)); bool ink=false;
        for(int y=0;y<72;++y)for(int x=0;x<256;++x)if(c.rgba[y*256+x]>>24) {
            ink=true;assert((c.rgba[y*256+x]>>24)<=128);assert(x>=4&&x<252&&y>=2&&y<70);
        }
        assert(ink);
    }
    at1::native_ui::Canvas out;out.width=42;out.rgba={123};
    assert(!at1::battle_names::render(8,lookup,out));assert(out.width==42&&out.rgba[0]==123);
    g.alpha.clear();assert(!at1::battle_names::render(0,lookup,out));assert(out.width==42&&out.rgba[0]==123);
    std::cout<<cases<<" exact isotropic half-pixel area/transpose cases;8 names/GS alpha/bounds/fallback PASS\n";
}

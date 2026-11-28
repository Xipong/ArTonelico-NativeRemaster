"""Scoped native texture coherence on the production page/CLUT tracker."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'


def test_packed_write_and_latch_generations(tmp_path):
    source = tmp_path / 'texture_versions.cpp'
    source.write_text(r'''
#include "native_texture_versions.hpp"
#include <cassert>
#include <random>
using namespace ps2::gs::gpu::hw::texture_import;

int main() {
    Versions tracking;
    Pages base, mip, cbp, unrelated;
    base.set(0); mip.set(1); cbp.set(2); unrelated.set(3);
    const auto color = base | mip;
    const auto direct = base | cbp;
    assert(tracking.revision(color) == 0);
    tracking.write(unrelated);
    assert(tracking.revision(color) == 0);
    tracking.write(mip);
    auto revision = tracking.revision(color);
    assert(revision && !tracking.revision(direct));
    tracking.write(cbp);
    assert(tracking.revision(color) == revision);
    assert(tracking.revision(direct) == tracking.revision(cbp));
    tracking.latch(5);
    const auto latched = tracking.revision(base,5);
    assert(latched > tracking.revision(direct));
    tracking.write(cbp); // do not reinterpret a latched palette as VRAM
    tracking.latch(6);
    assert(tracking.revision(base,5) == latched);
    assert(tracking.revision(base,6) > latched);
    tracking.latch(clut_slots+5);
    assert(tracking.revision(base,5) > latched);
    const auto epoch = tracking.epoch();
    tracking.clear();
    assert(tracking.epoch() != epoch);

    // CSM1/CT32/8-bit always overwrites the lower slots, regardless of the
    // antecedent slot. Provenance is captured when physical encoding occurs.
    Versions palettes;
    std::uint32_t full[]{0,1,0x3ffe,0,0,31,1,63,63,1023,256u<<16,0};
    palettes.latch(full);
    const auto old=palettes.palette(1,true);
    assert((old==PaletteIdentity{0,0x3ffe,true}));
    full[0]=1;full[1]=2;
    palettes.latch(full);
    assert(palettes.palette(2,true)==old && palettes.palette(2,false)!=palettes.palette(1,false));
    Pages wrapped;wrapped.set(0);
    palettes.write(wrapped);
    assert(palettes.palette(2,true)==old); // old physical latch still owns old colors
    full[0]=2;full[1]=3;
    palettes.latch(full);
    const auto reloaded=palettes.palette(3,true);
    assert((reloaded==PaletteIdentity{palettes.revision(wrapped),0x3ffe,true}));
    assert(reloaded!=old);
    full[1]=4;full[2]=0x3ffd;
    palettes.latch(full);
    assert(palettes.palette(4,true).revision==reloaded.revision && palettes.palette(4,true)!=reloaded);
    full[10]=16u<<16; // a physical write to the same slot loses the source proof
    palettes.latch(full);
    assert(!palettes.palette(4,true).canonical);
    const auto partial=palettes.palette(4,true);
    full[10]=256u<<16;full[4]=1; // CSM2 isn't the fixed lower-half layout
    palettes.latch(full);
    assert(!palettes.palette(4,true).canonical && palettes.palette(4,true)!=partial);
    palettes.clear();
    assert(!palettes.palette(3,true).canonical && palettes.palette(3,true)==palettes.palette(3,false));

    // Compare every physical page present in the actual wrapped texel
    // domain against the fast rectangle and leading/trailing chunk bounds.
    std::minstd_rand rng(9407);
    const auto oracle = [](Pages &p, unsigned bp, unsigned bw, unsigned pw, unsigned ph,
                           unsigned x, unsigned y) {
        const unsigned logical = (x%2048)/pw + (y%2048)/ph * std::max(1u,bw*64/pw);
        p.set((bp/32+logical)%512);
        if (bp%32) p.set((bp/32+logical+1)%512);
    };
    for (unsigned i=0;i<5000;++i) {
        const unsigned pw = i%2 ? 64 : 128, ph = 32u << (i%3);
        const std::uint32_t bp=rng()%16384, bw=rng()%64, x=rng()%2048, y=rng()%2048;
        const std::uint32_t w=1+rng()%160, h=1+rng()%110;
        Pages got, want;
        write_rectangle(got,bp,bw,pw,ph,x,y,w,h);
        for(unsigned row=0;row<h;++row)
            for(unsigned col=0;col<w;++col)
                oracle(want,bp,bw,pw,ph,x+col,y+row);
        assert(got == want);

        const std::uint32_t first=rng()%16000, n=rng()%1024;
        const std::uint32_t upload[]{bp,bw,0,x,y,w,first,n};
        want.reset();got.reset();
        write_upload(got,upload,pw,ph);
        for(unsigned k=first;k<first+n;++k)
            oracle(want,bp,bw,pw,ph,x+k%w,y+k/w);
        assert(got == want);
    }
    // Compare dense rows, wrapped ranges and combinations of sparse/dense
    // 64-page blocks with the exact per-page last writer.
    std::array<std::uint64_t,512> writers{};
    Versions mixed;
    for(unsigned sequence=1;sequence<=2000;++sequence) {
        const auto pattern=[&]() {
            Pages selected;
            for(unsigned base=0;base<512;base+=64) {
                const auto mode=rng()%4;
                for(unsigned p=base;p<base+64;++p)
                    if(mode==1 || (mode==2 && rng()%8==0)) selected.set(p);
            }
            return selected;
        };
        auto changed=pattern();changed.set(rng()%512);
        mixed.write(changed);
        const auto reads=pattern();
        std::uint64_t expected=0;
        for(unsigned p=0;p<512;++p) {
            if(changed[p]) writers[p]=sequence;
            if(reads[p]) expected=std::max(expected,writers[p]);
        }
        assert(mixed.revision(reads)==expected);
    }
    for(unsigned i=0;i<128;++i) {
        const unsigned bp=rng()%16384,bw=rng()%64,width=600+rng()%1449,height=450+rng()%1599;
        Pages got,want;
        write_rectangle(got,bp,bw,64,32,0,0,width,height);
        for(unsigned y=0;y<height;y+=32) for(unsigned x=0;x<width;x+=64)
            oracle(want,bp,bw,64,32,x,y);
        assert(got==want);
    }
    Pages wrap;
    write_rectangle(wrap,511*32+1,1,64,32,0,0,1,1);
    assert(wrap.count()==2 && wrap[511] && wrap[0]);
}
''')
    binary = tmp_path / 'texture_versions'
    command = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
               '-Wall', '-Wextra', '-Werror', '-I' + str(GPU), str(source), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    subprocess.run(command, check=True, timeout=30)
    subprocess.run([binary], check=True, timeout=30)

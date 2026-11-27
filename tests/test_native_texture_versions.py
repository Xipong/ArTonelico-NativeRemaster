"""Scoped native texture coherence on the production page/CLUT tracker."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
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

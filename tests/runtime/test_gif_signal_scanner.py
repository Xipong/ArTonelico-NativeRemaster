"""Check fragmented PACKED A+D scanning without starting PLAYER."""
import os
from pathlib import Path
import shlex
import subprocess


def test_fragmented_signal_scans(tmp_path):
    cpp = (Path(__file__).resolve().parents[2]
           / "upstream/runtime/runtime/src/gs/gif.cpp").read_text()
    path = cpp[cpp.index("struct Path {"):cpp.index("Path g_paths[4]")]
    scan_start = cpp.index("void scan(Path &")
    scan = cpp[scan_start:cpp.index("Path g_scan[4]", scan_start)]
    source = tmp_path / "gif_scan.cpp"
    source.write_text(r"""
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

using Effects = std::vector<std::pair<unsigned, std::uint64_t>>;
Effects actual;
namespace gs {
void signal(unsigned reg, std::uint64_t value) { actual.emplace_back(reg, value); }
void note_transfer(unsigned reg, std::uint64_t value) { actual.emplace_back(reg, value); }
}
union Reg128 { std::uint64_t d[2]; };
""" + path + scan + r"""
int main() {
    std::mt19937_64 rng(0x415431);
    for (unsigned i=0; i<12000; ++i) {
        const unsigned nreg=1+i%16, loops=1+rng()%24;
        std::uint64_t regs=0;
        const unsigned slot=rng()%nreg;
        for (unsigned r=0; r<16; ++r) {
            // Sweep no-address, one-address and multiple-address rows; leave
            // junk descriptors above NREG to check they cannot make a lane live.
            unsigned nibble=rng()%14;
            if ((i/16%4==1 && r==slot) || (i/16%4>=2 && rng()%2==0))
                nibble=14;
            regs |= std::uint64_t(nibble) << (r*4);
        }
        const unsigned total=loops*nreg;
        std::vector<std::uint64_t> wire((1+total)*2);
        wire[0] = loops | (std::uint64_t(nreg%16)<<60);
        wire[1] = regs;
        for (unsigned j=0; j<total; ++j) {
            wire[2+j*2] = rng();
            wire[3+j*2] = (rng() & ~0xffull) | (0x4f+rng()%21);
        }
        Effects expected;
        actual.clear();
        Path cursor;
        const auto *bytes=reinterpret_cast<const std::uint8_t *>(wire.data());
        unsigned at=0;
        while (at<total+1) {
            const unsigned count=std::min<unsigned>(1+rng()%37,total+1-at);
            scan(cursor,bytes+at*16,count);
            const auto end=at+count;
            for (unsigned j=std::max(1u,at); j<end; ++j) {
                const auto reg=wire[j*2+1]&0xff;
                const auto lane=(regs>>((j-1)%nreg*4))&15;
                if (lane==14 && ((reg>=0x50 && reg<=0x53) || (reg>=0x60 && reg<=0x62)))
                    expected.emplace_back(reg,wire[j*2]);
            }
            at=end;
            assert(cursor.active==(at<total+1));
            assert(cursor.loop==(at-1)/nreg && cursor.reg==(at-1)%nreg);
            assert(actual==expected);
        }
    }
}
""")
    exe = tmp_path / "gif_scan"
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    subprocess.run([*compiler, "-std=c++20", "-O2", str(source), "-o", str(exe)],
                   check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=30)

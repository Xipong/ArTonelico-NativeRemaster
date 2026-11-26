"""Native Qmap fog lights against the authenticated retail helper, without GPU."""
import os
from pathlib import Path
import subprocess

import pytest

from test_native_animation_timing import source_unit

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_native_qmap_lights_match_retail(tmp_path):
    raw = Path(os.getenv('AT1_GENERATED', ''))
    if not (raw / 'unit_0027.cpp').is_file() or not (raw / 'unit_0030.cpp').is_file():
        pytest.skip('requires authenticated raw retail AOT in AT1_GENERATED')
    original = source_unit(raw / 'unit_0030.cpp', '0030', 0x1c26e8, 0x1c26f0,
                           '1f04200fb6c740acdaaabb651efda2b4cf63f7f935f6b39f53b45d7a8220f21f')
    original += source_unit(raw / 'unit_0027.cpp', '0027', 0x19df70, 0x19e0c8,
                            '29ba1273f00a9073b05f8345e088725420c3c6e486ff57f413ba315d44235a51')
    source = r'''
#include "at1_qmap_atlas.hpp"
#include "ps2/generated.hpp"
#include <cassert>
#include <iostream>
#include <stdexcept>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t){throw std::runtime_error("unexpected I/O load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T){throw std::runtime_error("unexpected I/O store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("unexpected I/O load128");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("unexpected I/O store128");}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
}
using namespace ps2;
// ACTUAL RETAIL HELPERS

int main() {
    constexpr unsigned data=0x2000,object=0x3000,stack=0x5000,lights=0xd10de0;
    unsigned checks=0;
    st32(0xd10dd0,object);
    for (unsigned i=0;i<3;++i) st32(object+64+4*i,0);
    for (unsigned i=0;i<4;++i) st32(stack+224+4*i,0xabcd0080u);
    const auto verify=[&] {
        st8(data+68,0xa5u); // the original helper clears its stale light selector
        st8(data+76,0x99);
        std::array<std::uint8_t,80> before;
        std::memcpy(before.data(),g_ram+data,before.size());
        const auto native=at1_qmap_atlas::light_fog(data);
        assert(native && std::memcmp(before.data(),g_ram+data,before.size())==0);
        const auto shaded=at1_qmap_atlas::source_shading(stack,data,0);
        assert(shaded && shaded->rgba==0x80808080u && shaded->fog==(*native)[3]);
        assert(std::memcmp(before.data(),g_ram+data,before.size())==0);
        Cpu c{};c.r[4].w[0]=data;c.r[5].w[0]=data;
        c.r[29].w[0]=stack;c.r[31].w[0]=0x77777770;c.budget=100000;
        unit_0027(c,157,0);
        assert(c.pc==0x77777770 && c.r[29].w[0]==stack);
        const unsigned at=data+((ld32(data+68)&1u)?73:69);
        const std::array<std::uint8_t,4> expected{ld8(at),ld8(at+1),ld8(at+2),ld8(at+3)};
        if (*native!=expected) throw std::runtime_error("native fog differs at sample "+std::to_string(checks));
        ++checks;
    };
    const auto put_light=[&](unsigned i,unsigned enabled,unsigned radius,unsigned fog,float x,float y,float z) {
        st32(lights+32*i,std::bit_cast<unsigned>(x));
        st32(lights+32*i+4,std::bit_cast<unsigned>(y));
        st32(lights+32*i+8,std::bit_cast<unsigned>(z));
        st8(lights+32*i+16,fog);st8(lights+32*i+18,radius);st8(lights+32*i+19,enabled);
    };
    // First/second light, darkening/brightening, exact radius, zero radius,
    // and the adjacent representable positions all use the retail ordering.
    for (unsigned mask=0;mask<4;++mask)
    for (unsigned radius:{0u,1u,12u,255u})
    for (unsigned base:{0u,1u,63u,128u,254u,255u})
    for (unsigned target:{0u,20u,128u,255u})
    for (float weight:{0.f,.125f,.5f,.999999f,1.f,1.000001f,2.f}) {
        st32(data+69,(base<<24)|0x563412u);st32(data+73,0xdeadbeefu);
        put_light(0,mask&1,radius,target,float(radius)*100*weight,0,0);
        put_light(1,mask&2,20,255-target,20,30,40);
        verify();
    }
    // Three-dimensional positions exercise the exact vector reduction and
    // repeated transitions without inheriting a preceding quad's light flag.
    std::uint32_t seed=0x735e41;
    const auto next=[&]{seed=seed*1664525u+1013904223u;return seed;};
    for(unsigned i=0;i<2000;++i) {
        st32(data+69,next());st32(data+73,next());
        for(unsigned axis=0;axis<3;++axis)
            st32(object+64+axis*4,std::bit_cast<unsigned>(float(int(next()%10001)-5000)/16));
        for(unsigned light=0;light<2;++light) {
            const auto enabled=next()&1, radius=next()%256, fog=next()%256;
            const auto x=float(int(next()%20001)-10000)/8;
            const auto y=float(int(next()%20001)-10000)/8;
            const auto z=float(int(next()%20001)-10000)/8;
            put_light(light,enabled,radius,fog,x,y,z);
        }
        verify();
    }
    put_light(0,1,1,128,0,0,0);put_light(1,0,1,128,0,0,0);
    for(unsigned bad:{0u,kRamSize,0x3001u}) {
        st32(0xd10dd0,bad);
        assert(!at1_qmap_atlas::light_fog(data));
    }
    put_light(0,0,1,128,0,0,0);
    assert(at1_qmap_atlas::light_fog(data)); // no light reads an absent reference
    std::cout<<"native Qmap shading matches retail: "<<checks<<" samples\n";
}
'''
    cpp = tmp_path / 'qmap_shading.cpp'
    cpp.write_text(source.replace('// ACTUAL RETAIL HELPERS', original))
    exe = tmp_path / 'qmap_shading'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-g',
                    '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(RUNTIME / 'include'), str(cpp), '-o', str(exe)],
                   check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})

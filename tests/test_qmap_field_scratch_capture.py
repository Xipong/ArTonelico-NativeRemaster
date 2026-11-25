"""Authenticate side-only Qmap quad source fields before staging them for DMA."""
from pathlib import Path
import os
import subprocess


ROOT = Path(__file__).resolve().parents[1]
CPU = r'''
#include "at1_qmap_atlas.hpp"
#include <cassert>

namespace ps2 {
std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
}
using namespace ps2;
namespace field = at1_qmap_atlas::field_side;
namespace sides = atlas_dma::sides;

template<class T>
static void put(unsigned at, T value) { std::memcpy(g_ram+at,&value,sizeof value); }

struct Owner {
    static constexpr unsigned sp=0x2000, display=0x4000, slot=0x6000, data=0x8000;
    static constexpr unsigned descriptor=0xa000, records=0xb000, row=records+20;
    static constexpr unsigned handle=41, table=0xadeae0+handle*320, qwc=4;
    static constexpr unsigned x_origin=1728*16, y_origin=1824*16;
    static constexpr unsigned rgba=sp+224, fog_callback=0x58eba8, lights=0xd10de0;
    Cpu cpu{};
    unsigned bank;
    std::uint64_t tex0;

    Owner(unsigned kind,unsigned psm,unsigned extent,bool left)
        : bank(kScratchpadBase+unsigned(!left)*atlas_dma::bank_bytes),
          tex0(std::uint64_t{1} << 61 | std::uint64_t{0x2500} << 37 |
               std::uint64_t{1} << 34 | std::uint64_t(std::bit_width(extent)-1) << 30 |
               std::uint64_t(std::bit_width(extent)-1) << 26 | std::uint64_t(psm) << 20 |
               std::uint64_t(extent/64) << 14 | 0x600) {
        cpu.r[29].w[0]=sp; cpu.r[17].w[0]=display; cpu.r[16].w[0]=data;
        cpu.r[11].d[0]=!left; cpu.r[10].d[0]=left;
        cpu.r[9].d[0]=1; cpu.r[8].d[0]=1;
        put(sp+256,slot); put(sp+280,0x15f7b0u);
        put(slot,descriptor); put(slot+32,std::uint8_t{1}); put(slot+36,data);
        put(descriptor,records); put(descriptor+8,std::int16_t{1}); put(descriptor+12,kind);
        put(row,std::uint16_t{handle}); put(data+64,std::uint16_t{handle});
        put(table+16,std::uint16_t{1}); put(table+32,tex0);
        put(display,bank+qwc*16); put(display+4,bank); put(display+48,qwc);
        put(display+64,unsigned(!left)); put(display+100,std::int32_t{0});
        put(0xa77cfc,0x44200000u); put(0xa77d00,0x43e00000u);
        put(data+67,std::uint8_t(!left)); put(data+69,0x78123456u);
        for (unsigned i=0;i<4;++i) put(rgba+4*i,128u);

        constexpr std::array<unsigned,4> u_bytes{3,2,7,6}, v_bytes{5,4,9,8};
        constexpr std::array<unsigned,4> polygon_u{34,74,38,81}, polygon_v{19,24,71,68};
        put(row+2,std::int16_t{98}); put(row+4,std::int16_t{0});
        put(row+6,std::int16_t{0}); put(row+8,std::int16_t(extent-1));
        for (unsigned i=0;i<4;++i) {
            const auto u = kind==51 ? polygon_u[i] : i&1 ? 1u : 98u;
            const auto v = kind==51 ? polygon_v[i] : i&2 ? extent : 0u;
            if (kind==51) {
                put(row+u_bytes[i],std::uint8_t(u));
                put(row+v_bytes[i],std::uint8_t(v));
            }
            put(data+48+4*i,std::uint16_t(u*16));
            put(data+50+4*i,std::uint16_t(v*16));
            put(sp+160+16*i, (left ? x_origin-1280 : x_origin+10560)+(i&1)*1088+(kind==51 && i==2?32:0));
            put(sp+164+16*i, y_origin-224+(i&2)*896+(kind==51 && i==1?32:0));
            put(sp+168+16*i, 2381+29*i);
            put(sp+172+16*i, 1u);
        }
    }
};

int main() {
    static constexpr std::array<std::array<unsigned,3>,4> materials{
        {{50,0x13,128},{50,0x1b,128},{50,0x1b,256},{51,0x24,256}}};
    for (const auto &m : materials) for (bool left : {true,false}) {
        Owner s(m[0],m[1],m[2],left);
        const auto q=field::capture(s.cpu,true);
        assert(q && q->display==s.display && q->bank==s.bank);
        assert(q->quad.offset==64 && q->quad.tex0==s.tex0 && q->quad.context==!left);
        assert(q->quad.fog_color==0x123456 && q->quad.fog==0x78);
        for (unsigned i=0;i<4;++i) {
            using atlas_dma::word;
            const auto &p=q->quad.strip[i];
            const auto *xyz=g_ram+s.sp+160+16*i, *uv=g_ram+s.data+48+4*i;
            assert(p.x16==word<unsigned>(xyz) && p.y16==word<unsigned>(xyz+4) && p.z==2381+29*i);
            assert(p.u16==word<std::uint16_t>(uv) && p.v16==word<std::uint16_t>(uv+2));
        }

        sides::discard();
        atlas_dma::side_consumer=nullptr;
        at1_qmap_atlas::stage_side(s.cpu,true);
        assert(sides::pending.count==0);
        atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad>){};
        at1_qmap_atlas::stage_side(s.cpu,true);
        assert(sides::pending.count==1 && sides::pending.quads[0].fog==0x78);
        assert(atlas_dma::word<unsigned>(g_ram+s.display)==s.bank+64);
        assert(atlas_dma::word<unsigned>(g_ram+s.display+48)==s.qwc);
        assert(!field::capture(s.cpu,false));

        auto reject=[&](unsigned at,auto bad) {
            const auto saved=atlas_dma::word<decltype(bad)>(g_ram+at);
            put(at,bad);
            assert(!field::capture(s.cpu,true));
            put(at,saved);
            assert(field::capture(s.cpu,true));
        };
        reject(s.sp+280,0x15f7b4u);
        reject(s.slot+32,std::uint8_t{2});
        reject(s.slot+36,s.data+16);
        reject(s.descriptor+8,std::int16_t{-1});
        reject(s.row,std::uint16_t{s.handle+1});
        reject(s.descriptor+12,40u);
        reject(s.table+16,std::uint16_t{2});
        reject(s.table+32,s.tex0^std::uint64_t{1}<<34); // RGB-only texture
        reject(s.table+32,(s.tex0&~std::uint64_t{0x3fff})|0x2500); // aliases its CLUT
        reject(s.data+48,std::uint16_t{0x7000});
        reject(s.display+48,s.qwc-1);
        reject(s.sp+160,left?s.x_origin:s.x_origin+10239); // no longer entirely classic-outside
        reject(s.sp+172,0);
        reject(s.rgba+4,127u);
        reject(s.fog_callback,4u);
        reject(s.lights+19,std::uint8_t{1});
        reject(s.lights+51,std::uint8_t{1});
        s.cpu.r[9].d[0]=0;
        assert(!field::capture(s.cpu,true));
        s.cpu.r[9].d[0]=1;
        s.cpu.r[10].d[0]=1;
        s.cpu.r[11].d[0]=1;
        assert(!field::capture(s.cpu,true));
    }

    Owner s(50,0x1b,128,true);
    put(s.row+2,std::int16_t{-1});
    assert(!field::capture(s.cpu,true));
    put(s.row+2,std::int16_t{98});
    for (unsigned i=0;i<4;++i)
        put(s.sp+160+16*i,s.x_origin-3300+(i&1)*100); // past the wide left edge
    assert(!field::capture(s.cpu,true));
}
'''


def test_qmap_field_side_source_and_guards(tmp_path):
    source = tmp_path / 'capture.cpp'
    source.write_text('#include <bit>\n' + CPU)
    exe = tmp_path / 'capture'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'), str(source), '-o', str(exe)],
                   check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})

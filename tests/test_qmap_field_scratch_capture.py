"""Native Qmap visibility at the completed projection, before the ordinary writer."""
from pathlib import Path
import os
import subprocess


ROOT = Path(__file__).resolve().parents[1]
CPU = r'''
#include "at1_qmap_atlas.hpp"
#include <cassert>

namespace ps2 {
std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool g_watch_on=false;
}
using namespace ps2;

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

    Owner(unsigned kind,unsigned psm,unsigned extent,bool left,unsigned height=0)
        : bank(kScratchpadBase+unsigned(!left)*atlas_dma::bank_bytes),
          tex0(std::uint64_t{1} << 61 | std::uint64_t{0x2500} << 37 |
               std::uint64_t{1} << 34 | std::uint64_t(std::bit_width(height?height:extent)-1) << 30 |
               std::uint64_t(std::bit_width(extent)-1) << 26 | std::uint64_t(psm) << 20 |
               std::uint64_t(extent/64) << 14 | 0x600) {
        if (!height) height=extent;
        cpu.r[29].w[0]=sp; cpu.r[17].w[0]=display; cpu.r[16].w[0]=data;
        cpu.r[11].d[0]=!left; cpu.r[10].d[0]=left;
        cpu.r[9].d[0]=1; cpu.r[8].d[0]=1;
        put(sp+256,slot); put(sp+280,0x15f7b0u);
        put(slot,descriptor); put(slot+32,std::uint8_t{1}); put(slot+36,data);
        put(descriptor,records); put(descriptor+8,std::int16_t{1}); put(descriptor+12,kind);
        put(row,std::uint16_t{handle}); put(data+64,std::uint16_t{handle});
        put(table,unsigned(tex0&0x3fffu));put(table+4,unsigned((tex0>>37)&0x3fffu));
        put(table+16,std::uint16_t{1}); put(table+32,tex0);
        put(display,bank+qwc*16); put(display+4,bank); put(display+48,qwc);
        put(display+64,unsigned(!left)); put(display+100,std::int32_t{0});
        put(0xa77cfc,0x44200000u); put(0xa77d00,0x43e00000u);
        put(data+67,std::uint8_t(!left)); put(data+69,0x78123456u);
        for (unsigned i=0;i<4;++i) put(rgba+4*i,128u);

        constexpr std::array<unsigned,4> u_bytes{3,2,7,6}, v_bytes{5,4,9,8};
        constexpr std::array<unsigned,4> polygon_u{34,74,38,81}, polygon_v{19,24,71,68};
        put(row+2,std::int16_t{98}); put(row+4,std::int16_t{0});
        put(row+6,std::int16_t{0}); put(row+8,std::int16_t(height-1));
        for (unsigned i=0;i<4;++i) {
            const auto u = kind==51 ? polygon_u[i] : i&1 ? 1u : 98u;
            const auto v = kind==51 ? polygon_v[i] : i&2 ? height : 0u;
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
    // Every combination of the two old horizontal results must produce
    // the same native decision for the same authenticated projected quad.
    // Unknown ownership, invalid W, 4:3 and absent capability stay stock.
    using at1_scene_visibility::Decision;
    gs::authored_scene::wide_geometry_owner.store(true);
    for(bool left:{false,true})for(unsigned kind:{50u,51u}) {
        Owner shape(kind,0x1b,128,left);
        for(int outside:{-256,-1,0,1,1706,1707,1900}) {
            const int edge=int(shape.x_origin)+(left?0:640*16);
            const int x=left?edge-outside-256:edge+outside;
            for(unsigned i=0;i<4;++i)put(shape.sp+160+16*i,unsigned(x+int(i&1)*256));
            const bool visible=outside<1707;
            for(unsigned flags=0;flags<4;++flags) {
                shape.cpu.r[11].d[0]=flags&1u;
                shape.cpu.r[10].d[0]=(flags>>1)&1u;
                const auto before=shape.cpu;
                const auto cursor=atlas_dma::word<unsigned>(g_ram+shape.display);
                assert(at1_qmap_atlas::visibility(shape.cpu,true)==(visible?Decision::visible:Decision::outside));
                for(unsigned reg:{10u,11u}) {
                    assert(at1_qmap_atlas::reject_visibility(shape.cpu,true,reg)==!visible);
                    assert(at1_qmap_atlas::reject_visibility(shape.cpu,false,reg)==(shape.cpu.r[reg].d[0]==0));
                }
                assert(!std::memcmp(&before,&shape.cpu,sizeof before));
                assert(atlas_dma::word<unsigned>(g_ram+shape.display)==cursor);
            }
        }
        shape.cpu.r[10].d[0]=0;shape.cpu.r[11].d[0]=1;
        put(shape.sp+172,0u);
        assert(at1_qmap_atlas::visibility(shape.cpu,true)==Decision::unavailable);
        assert(at1_qmap_atlas::reject_visibility(shape.cpu,true,10));
        assert(!at1_qmap_atlas::reject_visibility(shape.cpu,true,11));
        put(shape.sp+172,1u);
        put(shape.descriptor+12,40u);
        assert(at1_qmap_atlas::visibility(shape.cpu,true)==Decision::unavailable);
        put(shape.descriptor+12,kind);
        g_watch_on=true;
        assert(at1_qmap_atlas::visibility(shape.cpu,true)==Decision::unavailable);
        g_watch_on=false;
    }
    // The ordinary writer owns both RAM and scratch backing. Live UVs and
    // material residency are not visibility flags.
    for(bool left:{false,true}) for(unsigned kind:{50u,51u})
    for(bool ram:{false,true}) for(bool adjust_uv:{false,true}) {
        Owner shape(kind,0x1b,128,left);
        const unsigned bank=ram?0x1000000u:shape.bank;
        put(shape.display+4,bank);put(shape.display,bank+64);
        const auto uv=atlas_dma::word<std::uint16_t>(g_ram+shape.data+48);
        if(adjust_uv)put(shape.data+48,std::uint16_t(uv+8));
        for(int outside:{-64,0,1,16,400,1024,1706,1707,1800}) {
            const int edge=int(shape.x_origin)+(left?0:640*16);
            const int x=left?edge-outside-800:edge+outside;
            for(unsigned i=0;i<4;++i)put(shape.sp+160+16*i,unsigned(x+int(i&1)*800));
            const auto before=shape.cpu;
            assert(at1_qmap_atlas::visibility(shape.cpu,true)==
                   (outside<1707?Decision::visible:Decision::outside));
            assert(!std::memcmp(&before,&shape.cpu,sizeof before));
            assert(atlas_dma::word<std::uint16_t>(g_ram+shape.data+48)==uv+8u*adjust_uv);
            assert(atlas_dma::word<unsigned>(g_ram+shape.display)==bank+64);
        }
    }
    for(bool left:{false,true}) for(unsigned kind:{50u,51u}) {
        Owner s(kind,0x1b,128,left);
        const auto decision=[&] { return at1_qmap_atlas::visibility(s.cpu,true); };
        const auto fallback=[&] {
            assert(decision()==Decision::unavailable);
            for(unsigned reg:{10u,11u})
                assert(at1_qmap_atlas::reject_visibility(s.cpu,true,reg)==(s.cpu.r[reg].d[0]==0));
        };
        assert(decision()==Decision::visible);
        // Nearly full valid bank, pending texture/CLUT, negative EE budget:
        // these belong to the unchanged writer, not the aperture.
        put(s.display,s.bank+510*16);put(s.display+48,511u);
        put(s.table,0xffffffffu);put(s.table+304,std::uint16_t(0));put(s.table+306,std::uint16_t(1));
        s.cpu.budget=-100;
        assert(decision()==Decision::visible);
        put(s.display,s.bank+64);put(s.display+48,s.qwc);
        s.cpu.budget=100000;
        const auto invalid=[&]<class T>(unsigned addr,T bad) {
            const auto old=atlas_dma::word<T>(g_ram+addr);
            put(addr,bad);fallback();put(addr,old);
            assert(decision()==Decision::visible);
        };
        invalid(s.sp+280,0u);
        invalid(s.slot+32,std::uint8_t(0));
        invalid(s.slot+36,0u);
        invalid(s.data+64,std::uint16_t(s.handle+1));
        invalid(s.data+67,std::uint8_t(2));
        invalid(s.display,s.bank+65);
        invalid(s.display+48,3u);
        invalid(s.display+100,-1);
        invalid(s.sp+160,65536u);
        invalid(s.sp+164,65536u);
        invalid(s.sp+168,0x1000000u);
        invalid(s.sp+172,0u);
        invalid(s.data+48,std::uint16_t(0x4000));
        s.cpu.r[9].d[0]=0;fallback();s.cpu.r[9].d[0]=1;
        s.cpu.r[8].d[0]=0;fallback();s.cpu.r[8].d[0]=1;

        // Both actual triangles matter; convexity is not a writer contract.
        const int x=int(s.x_origin)+(left?-1200:10900),y=s.y_origin;
        const auto shape=[&](std::array<int,4> xs,std::array<int,4> ys,Decision expected) {
            for(unsigned i=0;i<4;++i) {
                put(s.sp+160+16*i,unsigned(x+(left?xs[i]:-xs[i])));
                put(s.sp+164+16*i,unsigned(y+ys[i]));
            }
            assert(decision()==expected);
        };
        shape({0,100,0,-100},{0,0,100,300},Decision::visible);
        shape({0,100,0,100},{0,0,100,0},Decision::visible);
        shape({0,100,50,100},{0,0,0,100},Decision::visible);
        shape({0,100,0,0},{0,0,100,0},Decision::visible);
        shape({0,50,100,150},{0,50,100,150},Decision::unavailable);
        fallback();
    }
    for(bool left:{false,true}) for(unsigned handle:{41u,2277u,4096u}) {
        Owner s(50,0x1b,256,left);
        constexpr unsigned descriptor=0xc000,row=0xd000;
        std::memcpy(g_ram+descriptor,g_ram+s.descriptor,16);
        std::memcpy(g_ram+row,g_ram+s.row,20);
        put(s.slot,descriptor);put(descriptor,row);put(descriptor+8,std::int16_t(0));
        put(row,std::uint16_t(handle));put(s.data+64,std::uint16_t(handle));
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::visible);
    }
    gs::authored_scene::wide_geometry_owner.store(false);
    Owner disabled(50,0x1b,128,true);
    assert(at1_qmap_atlas::visibility(disabled.cpu,true)==Decision::unavailable);
}
'''


def test_qmap_field_native_visibility_and_guards(tmp_path):
    source = tmp_path / 'capture.cpp'
    source.write_text('#include <bit>\n' + CPU)
    exe = tmp_path / 'capture'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'), str(source), '-o', str(exe)],
                   check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})

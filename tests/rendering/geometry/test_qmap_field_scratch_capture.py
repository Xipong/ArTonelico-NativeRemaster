"""Native Qmap visibility at the completed projection, before the ordinary writer."""
from pathlib import Path
import os
import subprocess


ROOT = Path(__file__).resolve().parents[3]
CPU = r'''
#include "at1_qmap_atlas.hpp"
#include <cassert>
#include <vector>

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

// The only remaining atlas wire describes the bytes of a real Qmap packet.
// Stale or malformed metadata may not discard the original GIF prefix.
static void cell_wire() {
    using namespace atlas_dma;
    std::array<std::uint8_t,quad_bytes> stream{};
    Message m{};
    m.epoch=epoch.load();m.qwc=quad_words;m.count=1;m.stream=stream;
    const Cell cell{8,16,15,31};
    m.claims[0]={0,{cell,1,{}}};
    const auto store=[&]<class T>(unsigned offset,T value) {
        std::memcpy(stream.data()+offset,&value,sizeof value);
    };
    store(0,0xa0ba400000008001ull);
    store(8,0xffffff4343434361ull);
    store(32,(0x13ull<<20)|(7ull<<26)|(7ull<<30));
    for(unsigned i=0;i<4;++i) {
        store((3+2*i)*16,16u*((i&1)?cell.right+1u:cell.left));
        store((3+2*i)*16+4,16u*((i&2)?cell.bottom+1u:cell.top));
    }
    assert(valid(m));
    const WireHeader prefix{m.epoch,m.count,0};
    std::vector<std::uint8_t> storage(quad_bytes+sizeof(prefix)+sizeof(Claim));
    std::memcpy(storage.data(),stream.data(),quad_bytes);
    std::memcpy(storage.data()+quad_bytes,&prefix,sizeof prefix);
    std::memcpy(storage.data()+quad_bytes+sizeof prefix,m.claims.data(),sizeof(Claim));
    const std::span<const std::uint8_t> wire(storage);
    Message received{};
    assert(decode(m.qwc,wire,received) && received.count==1 && received.qwc==m.qwc);
    assert(received.stream.data()==wire.data() && received.stream.size()==quad_bytes);
    assert(!std::memcmp(&received.claims[0],&m.claims[0],sizeof(Claim)));
    // A front queue item can be unaligned: validation uses copied values.
    std::vector<std::uint8_t> unaligned(1);
    unaligned.insert(unaligned.end(),wire.begin(),wire.end());
    assert(decode(m.qwc,std::span(unaligned).subspan(1),received));
    const auto preserved=[&] {
        assert(original_bytes(m.qwc,storage).size()==quad_bytes);
        assert(!std::memcmp(original_bytes(m.qwc,storage).data(),m.stream.data(),quad_bytes));
    };
    auto truncated=m;truncated.stream=m.stream.first(quad_bytes-16);
    assert(!valid_stream(truncated) && !valid(truncated));
    const auto original=storage;
    auto header=word<WireHeader>(storage.data()+quad_bytes);
    header.reserved=1;
    std::memcpy(storage.data()+quad_bytes,&header,sizeof header);
    assert(!decode(m.qwc,storage,received));preserved();
    storage=original;
    storage.pop_back();
    assert(!decode(m.qwc,storage,received));preserved();
    storage=original;
    reset_epoch();
    assert(!decode(m.qwc,storage,received));preserved();

    // Real RAM admission does not create a private payload before posting.
    // The matched interval belongs to this DMA call and the claim is single-use.
    constexpr unsigned address=0x10200;
    assert(stage(address,stream,m.claims[0].proof));
    Message sealed{};
    assert(seal(address,stream,true,sealed) && valid(sealed));
    assert(sealed.stream.data()==stream.data() && sealed.stream.size()==stream.size());
    assert(!seal(address,stream,true,sealed));
}
int main() {
    cell_wire();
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
                auto candidate=shape.cpu;
                assert(at1_qmap_atlas::reject_quad_horizontal(candidate,true)==!visible);
                assert(candidate.budget==before.budget-(visible ? 4 : 2));
                candidate=shape.cpu;
                assert(at1_qmap_atlas::reject_quad_horizontal(candidate,false)==(flags!=3u));
                assert(candidate.budget==before.budget-((flags&1u) ? 4 : 2));
                assert(!std::memcmp(&before,&shape.cpu,sizeof before));
                assert(atlas_dma::word<unsigned>(g_ram+shape.display)==cursor);
            }
        }
        shape.cpu.r[10].d[0]=0;shape.cpu.r[11].d[0]=1;
        put(shape.sp+172,0u);
        assert(at1_qmap_atlas::visibility(shape.cpu,true)==Decision::unavailable);
        {
            auto candidate=shape.cpu;
            assert(at1_qmap_atlas::reject_quad_horizontal(candidate,true));
            assert(candidate.budget==shape.cpu.budget-4);
        }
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
            auto candidate=s.cpu;
            assert(at1_qmap_atlas::reject_quad_horizontal(candidate,true)==
                   (!s.cpu.r[11].d[0] || !s.cpu.r[10].d[0]));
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
    // The same authenticated source candidate at x=-160 or x=800 is
    // outside 16:9, inside 8:3, and stock-owned on the identity chart.
    for (bool left : {false,true}) {
        Owner s(50,0x1b,128,left);
        for (unsigned i=0;i<4;++i) put(s.sp+160+16*i,s.x_origin+(left?-176:800)*16+(i&1)*256);
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::outside);
        ::at1::camera::publish_x_scale(.5f);
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::visible);
        put(s.sp+172,0u); // invalid W still belongs to stock
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::unavailable);
        put(s.sp+172,1u);
        ::at1::camera::publish_x_scale(1.f);
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::unavailable);
        ::at1::camera::publish_x_scale(.75f);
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
                    '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'), str(source), '-o', str(exe)],
                   check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})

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
bool g_watch_on=false;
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

// Test the separately available side metadata transport, independently
// of production visibility admission. Do not use a successful stage to
// suppress the ordinary writer.
static bool stage_capture_for_transport(const Cpu &cpu,bool wide) {
    if(!atlas_dma::side_consumer || g_watch_on)return false;
    const auto capture=field::capture(cpu,wide);
    return capture && capture->material_ready &&
        sides::stage(capture->display,capture->bank,capture->quad);
}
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
                assert(atlas_dma::word<unsigned>(g_ram+shape.display)==cursor && !sides::pending.count);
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
    gs::authored_scene::wide_geometry_owner.store(false);
    static_assert(atlas_dma::SideQuad{}.rgba==0x80808080u);
    static constexpr std::array<std::array<unsigned,3>,12> materials{
        {{50,0x13,128},{50,0x1b,128},{50,0x1b,256},{51,0x24,256},{51,0x2c,256},
         {50,0x13,256},{50,0x14,128},{50,0x24,128},{50,0x2c,256},
         {51,0x13,128},{51,0x1b,256},{51,0x14,128}}};
    for (const auto &m : materials) for (bool left : {true,false}) {
        Owner s(m[0],m[1],m[2],left);
        const auto q=field::capture(s.cpu,true);
        assert(q && q->display==s.display && q->bank==s.bank);
        assert(q->quad.offset==64 && q->quad.tex0==s.tex0 && q->quad.context==!left);
        assert(q->quad.fog_color==0x123456 && q->quad.fog==0x78);
        assert(q->quad.rgba==0x80808080u);
        for (unsigned i=0;i<4;++i) {
            using atlas_dma::word;
            const auto &p=q->quad.strip[i];
            const auto *xyz=g_ram+s.sp+160+16*i, *uv=g_ram+s.data+48+4*i;
            assert(p.x16==word<unsigned>(xyz) && p.y16==word<unsigned>(xyz+4) && p.z==2381+29*i);
            assert(p.u16==word<std::uint16_t>(uv) && p.v16==word<std::uint16_t>(uv+2));
        }

        sides::discard();
        gs::authored_scene::wide_geometry_owner.store(false);
        atlas_dma::side_consumer=nullptr;
        assert(!at1_qmap_atlas::route_side(s.cpu,true));
        assert(sides::pending.count==0);
        // A renderer may accept the transport callback but decline its later
        // draw. Ready material must still enter the ordinary source writer.
        atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad>){};
        assert(!at1_qmap_atlas::route_side(s.cpu,true)); // private sink cannot grant scene authority
        gs::authored_scene::wide_geometry_owner.store(true);
        atlas_dma::side_consumer=nullptr;
        assert(at1_qmap_atlas::route_side(s.cpu,true)); // primary scene owns visibility without a private sink
        atlas_dma::side_consumer=[](const gs::State &,std::span<const atlas_dma::SideQuad>){};
        atlas_dma::side_only_publisher=[](std::uint64_t,std::span<const atlas_dma::SideQuad>){return false;};
        const auto before_route=s.cpu;
        const auto original_qwc=atlas_dma::word<unsigned>(g_ram+s.display+48);
        assert(at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);
        assert(!std::memcmp(&s.cpu,&before_route,sizeof before_route));
        assert(atlas_dma::word<unsigned>(g_ram+s.display+48)==original_qwc);
        assert(stage_capture_for_transport(s.cpu,true));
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
        // A small positive index cannot turn a null base into a valid row.
        std::memcpy(g_ram+20,g_ram+s.row,20);
        reject(s.descriptor,0u);
        reject(s.descriptor+8,std::int16_t{-1});
        reject(s.row,std::uint16_t{s.handle+1});
        reject(s.descriptor+12,40u);
        reject(s.table+16,std::uint16_t{2});
        reject(s.table+32,s.tex0^std::uint64_t{1}<<34); // RGB-only texture
        reject(s.table+32,(s.tex0&~std::uint64_t{0x3fff})|0x2500); // aliases its CLUT
        reject(s.data+48,std::uint16_t{0x7000});
        reject(s.display+48,s.qwc-1);
        // A preceding 10E194 material reservation can charge more QWs
        // than the physical tag prefix. Keep the original counters and
        // attach to the byte frontier, never the charged counter.
        sides::discard();
        put(s.display+48,s.qwc+1);
        const auto padded=field::capture(s.cpu,true);
        assert(padded && padded->quad.offset==64);
        assert(at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);
        assert(stage_capture_for_transport(s.cpu,true) && sides::pending.count==1);
        assert(sides::pending.quads[0].offset==64);
        assert(atlas_dma::word<unsigned>(g_ram+s.display+48)==s.qwc+1);
        assert(atlas_dma::word<unsigned>(g_ram+s.display)==s.bank+64);
        sides::discard();put(s.display+48,s.qwc);
        reject(s.display,s.bank+65);
        reject(s.display,s.bank-16);
        reject(s.display+48,512u);

        // Geometric evidence is independent of the diagnostic DMA frontier.
        // An invalid writer ABI must still prevent unsafe guest emission.
        put(s.display+48,512u);
        assert(field::geometry(s.cpu,true) && !field::capture(s.cpu,true));
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::unavailable);
        assert(!at1_qmap_atlas::route_side(s.cpu,true));
        // A consistent almost-full bank, material upload and EE debt
        // are ordinary writer work, not a reason to hide the quad.
        sides::discard();
        const auto saved_budget=s.cpu.budget;
        s.cpu.budget=-100;
        put(s.display+48,511u);put(s.display,s.bank+510*16);
        const auto saved_clut=atlas_dma::word<std::uint16_t>(g_ram+s.table+306);
        put(s.table+306,std::uint16_t{1});
        assert(field::geometry(s.cpu,true) && at1_qmap_atlas::route_side(s.cpu,true));
        assert(at1_qmap_atlas::visibility(s.cpu,true)==Decision::visible);
        assert(!sides::pending.count && s.cpu.budget==-100);
        put(s.table+306,saved_clut);
        s.cpu.budget=saved_budget;
        put(s.display+48,s.qwc);put(s.display,s.bank+64);

        // A legitimate side-only first tile writes no original QW. An
        // inconsistent cursor still fails. An empty bank is never a DMA send;
        // only the separately authenticated final frontier may publish it.
        put(s.display+48,0u);
        assert(!field::capture(s.cpu,true));
        put(s.display,s.bank);
        const auto first=field::capture(s.cpu,true);
        assert(first && first->quad.offset==0);
        sides::discard();
        assert(at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);
        assert(stage_capture_for_transport(s.cpu,true));
        at1_qmap_atlas::arm(s.display,0);
        assert(sides::pending.count==1 && !sides::armed());
        // Arm only after an ordinary tag actually exists in the same bank.
        constexpr std::array<std::uint64_t,4> original{0x1000000000008001,1,0x1234,0};
        const auto bytes=std::span(reinterpret_cast<const std::uint8_t *>(original.data()),sizeof original);
        at1_qmap_atlas::arm(s.display,2);
        atlas_dma::Message m{};
        assert(sides::seal(0x80000000u+s.bank-kScratchpadBase,bytes,true,m));
        assert(m.side_count==1 && m.sides[0].offset==0 && m.qwc==2);
        assert(!std::memcmp(m.stream.data(),bytes.data(),bytes.size()));
        static unsigned empty_publications=0;
        atlas_dma::side_only_publisher=[](std::uint64_t epoch,std::span<const atlas_dma::SideQuad> quads) noexcept {
            assert(atlas_dma::current(epoch) && quads.size()==1 && quads[0].offset==0);
            ++empty_publications;return true;
        };
        for(const auto pc:{0x106a4cu,0x106bacu}) {
            sides::discard();assert(stage_capture_for_transport(s.cpu,true));
            auto flush=s.cpu;flush.r[16].d[0]=s.display;flush.r[17].d[0]=0xade670;
            flush.r[31].d[0]=pc;
            const auto before=empty_publications;
            const auto refuse=[&](const Cpu &cpu,unsigned source,bool wide) {
                assert(!at1_qmap_atlas::finish_empty(cpu,source,wide));
                assert(sides::pending.count==1 && empty_publications==before);
            };
            refuse(flush,pc,false);refuse(flush,pc+4,true);
            for(const auto reg:{16u,17u,29u,31u}) {
                auto bad=flush;bad.r[reg].d[0]+=4;refuse(bad,pc,true);
            }
            const auto invalid=[&](unsigned at,unsigned value) {
                const auto saved=atlas_dma::word<unsigned>(g_ram+at);
                put(at,value);refuse(flush,pc,true);put(at,saved);
            };
            invalid(s.display,s.bank+16);
            invalid(s.display+4,s.bank^8192u);
            invalid(s.display+48,1);
            invalid(s.display+64,2);
            invalid(s.display+100,0xffffffffu);
            const auto cpu_before=flush;
            assert(at1_qmap_atlas::finish_empty(flush,pc,true));
            assert(!std::memcmp(&flush,&cpu_before,sizeof flush));
            assert(empty_publications==before+1 && !sides::pending.count && !sides::armed());
            assert(!at1_qmap_atlas::finish_empty(flush,pc,true));
            assert(empty_publications==before+1);
        }
        // Neither a nonempty prefix nor a zero-byte tail proves this
        // culled material resident. A miss must continue the ordinary
        // source writer, never publish a stale TEX0/CLUT side record.
        for(const auto &[at,bad]:{
            std::pair{s.table,0xffffffffu},std::pair{s.table,unsigned(s.tex0&0x3fff)+1},
            std::pair{s.table+4,0xffffffffu},std::pair{s.table+4,unsigned((s.tex0>>37)&0x3fff)+1},
            std::pair{s.table+304,1u}}) {
            const auto saved=atlas_dma::word<unsigned>(g_ram+at);put(at,bad);
            const auto captured=field::capture(s.cpu,true);
            assert(captured && !captured->material_ready);
            for(unsigned qwc:{0u,2u}) {
                put(s.display,s.bank+qwc*16);put(s.display+48,qwc);
                sides::discard();
                const auto before=s.cpu;
                assert(at1_qmap_atlas::route_side(s.cpu,true));
                assert(!std::memcmp(&s.cpu,&before,sizeof before));
                assert(!sides::pending.count && !sides::armed());
                assert(atlas_dma::word<unsigned>(g_ram+s.display)==s.bank+qwc*16);
            }
            put(s.display,s.bank);put(s.display+48,0u);
            put(at,saved);
        }
        put(s.display,s.bank+s.qwc*16);
        put(s.display+48,s.qwc);
        reject(s.sp+160,left?s.x_origin+1:s.x_origin+10239); // no longer entirely classic-outside
        // Exact classic boundary has no canonical samples. Quantization of
        // the last projected coordinate must not create a one-tick hole.
        const unsigned edge=left?s.x_origin:s.x_origin+10240;
        const unsigned v=left?1u:0u;
        const unsigned at=s.sp+160+16*v;
        const unsigned previous=atlas_dma::word<unsigned>(g_ram+at);
        put(at,edge);
        assert(field::capture(s.cpu,true));
        put(at,previous);
        reject(s.sp+172,0);
        // The original PACKED RGBA lanes consume one low byte apiece. Flat
        // tint and translucency are valid source data, not a reason to lose
        // the side quad; unrelated high bytes must never change the color.
        for (const auto rgba : {0x00000000u,0x40d040b0u,0x80ab7f01u,0xff0100c1u,0xffffffffu,0x80808080u}) {
            for (const auto upper : {0u,0xa5fffe00u}) {
                for (unsigned i=0;i<4;++i) put(s.rgba+4*i,upper|((rgba>>(8*i))&255u));
                const auto tinted=field::capture(s.cpu,true);
                assert(tinted && tinted->quad.rgba==rgba);
                assert(tinted->quad.fog==q->quad.fog && tinted->quad.fog_color==q->quad.fog_color);
                sides::discard();
                assert(at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);
                assert(stage_capture_for_transport(s.cpu,true));
                assert(sides::pending.count==1 && sides::pending.quads[0].rgba==rgba);
            }
        }
        for (unsigned i=0;i<4;++i) put(s.rgba+4*i,128u);
        reject(s.fog_callback,4u);
        // An unsupported private shading/texture contract does not make
        // the source geometry invisible. The stock writer owns it.
        sides::discard();
        put(s.fog_callback,4u);
        assert(at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);
        put(s.fog_callback,0u);
        const auto saved_tex0=atlas_dma::word<std::uint64_t>(g_ram+s.table+32);
        put(s.table+32,saved_tex0^(std::uint64_t{1}<<34));
        assert(at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);
        put(s.table+32,saved_tex0);
        g_watch_on=true;assert(!at1_qmap_atlas::route_side(s.cpu,true) && !sides::pending.count);g_watch_on=false;
        assert(!at1_qmap_atlas::route_side(s.cpu,false) && !sides::pending.count);
        reject(s.lights+19,std::uint8_t{1});
        reject(s.lights+51,std::uint8_t{1});
        s.cpu.r[9].d[0]=0;
        assert(!field::capture(s.cpu,true));
        assert(!at1_qmap_atlas::route_side(s.cpu,true));
        s.cpu.r[9].d[0]=1;
        s.cpu.r[10].d[0]=1;
        s.cpu.r[11].d[0]=1;
        assert(!field::capture(s.cpu,true));
        assert(!at1_qmap_atlas::route_side(s.cpu,true));
    }

    // As the source's projected edge crosses the old aperture, the
    // original writer must continue in every visible tick. For quantized
    // equality test either possible completed float-cull receipt: the
    // ordinary path or the recovered native-visible path must own it.
    for(bool left:{false,true}) for(unsigned kind:{50u,51u})
    for(bool ram:{false,true}) for(bool adjust_uv:{false,true}) {
        Owner shape(kind,0x1b,128,left);
        const unsigned bank=ram?0x1000000u:shape.bank;
        put(shape.display+4,bank);put(shape.display,bank+64);
        const auto uv=atlas_dma::word<std::uint16_t>(g_ram+shape.data+48);
        if(adjust_uv)put(shape.data+48,std::uint16_t(uv+8));
        for(int shift=-64;shift<=64;++shift) {
            const int boundary=int(shape.x_origin)+(left?0:10240);
            const int terminal=boundary+shift;
            for(unsigned i=0;i<4;++i) {
                const int x=left?terminal-256+int(i&1)*256:terminal+int(i&1)*256;
                put(shape.sp+160+16*i,unsigned(x));
            }
            const bool stock_visible=left?shift>=0:shift<0;
            shape.cpu.r[11].d[0]=left?stock_visible:1;
            shape.cpu.r[10].d[0]=left?1:stock_visible;
            sides::discard();
            assert(stock_visible || at1_qmap_atlas::route_side(shape.cpu,true));
            assert(!sides::pending.count);
            assert(atlas_dma::word<std::uint16_t>(g_ram+shape.data+48)==uv+8u*adjust_uv);
            assert(atlas_dma::word<unsigned>(g_ram+shape.display)==bank+64);
            assert(!at1_qmap_atlas::route_side(shape.cpu,false));
            if(shift==0) {
                shape.cpu.r[left?11:10].d[0]=0;
                assert(at1_qmap_atlas::route_side(shape.cpu,true) && !sides::pending.count);
            }
        }
    }

    // Geometry admission and writer ownership must agree for live UVs and
    // both packet backings. Scratch staging success cannot suppress a draw,
    // while RAM or half-texel UVs must not make a visible quad disappear.
    for(bool left:{false,true}) for(unsigned kind:{50u,51u})
    for(bool ram:{false,true}) for(bool adjust_uv:{false,true}) {
        Owner tile(kind,0x1b,128,left);
        const unsigned bank=ram?0x1000000u:tile.bank;
        put(tile.display+4,bank);put(tile.display,bank+64);
        const auto uv=atlas_dma::word<std::uint16_t>(g_ram+tile.data+48);
        if(adjust_uv)put(tile.data+48,std::uint16_t(uv+8));
        const int width=800,edge=int(tile.x_origin)+(left?0:640*16);
        for(int outside:{-8,0,1,16,400,1024,1800}) {
            const int x=left?edge-outside-width:edge+outside;
            for(unsigned i=0;i<4;++i)put(tile.sp+160+16*i,unsigned(x+(i&1)*width));
            tile.cpu.r[left?11:10].d[0]=outside<0;
            sides::discard();
            const auto before=tile.cpu;
            assert(at1_qmap_atlas::route_side(tile.cpu,true)==(outside>=0 && outside<1707));
            assert(!sides::pending.count && !std::memcmp(&tile.cpu,&before,sizeof before));
            assert(atlas_dma::word<std::uint16_t>(g_ram+tile.data+48)==uv+8u*adjust_uv);
            assert(atlas_dma::word<unsigned>(g_ram+tile.display)==bank+64);
        }
    }

    // Width and height are independent. Touch the long edge on both
    // orientations, including the exact inclusive terminal writer corner.
    for (bool left : {false,true}) for (bool tall : {false,true}) {
        const unsigned w=tall?128:256, h=tall?256:128;
        Owner rect(50,0x1b,w,left,h);
        put(rect.row+6,std::int16_t(w-1));
        for (unsigned i : {1u,3u}) put(rect.data+48+4*i,std::uint16_t(w*16));
        const auto admitted=field::capture(rect.cpu,true);
        assert(admitted && admitted->quad.strip[3].u16==w*16 && admitted->quad.strip[3].v16==h*16);
        // Using width as height (or vice versa) used to accept the wrong UV
        // boundary once the square-only admission was relaxed.
        put(rect.row+8,std::int16_t(h));
        for (unsigned i : {2u,3u}) put(rect.data+50+4*i,std::uint16_t((h+1)*16));
        assert(!field::capture(rect.cpu,true));
        put(rect.row+8,std::int16_t(h-1));
        for (unsigned i : {2u,3u}) put(rect.data+50+4*i,std::uint16_t(h*16));
        put(rect.table+32,(rect.tex0&~std::uint64_t{0x3fff})|0x3f00);
        assert(!field::capture(rect.cpu,true)); // wraps VRAM
        put(rect.table+32,rect.tex0 ^ (std::uint64_t{1}<<14));
        assert(!field::capture(rect.cpu,true)); // mismatched stride
    }

    // Only a private quad needs four convex corners. Route the remaining
    // projected area through the ordered writer, including overlapping faces.
    for (bool left : {false,true}) for (unsigned kind : {50u,51u}) {
        Owner shape(kind,0x1b,128,left);
        const int x=int(shape.x_origin)+(left?-1200:10900), y=shape.y_origin;
        const auto check=[&](std::array<int,4> xs,std::array<int,4> ys,bool visible) {
            for(unsigned i=0;i<4;++i) {
                put(shape.sp+160+16*i,unsigned(x+(left ? xs[i] : -xs[i])));
                put(shape.sp+164+16*i,unsigned(y+ys[i]));
            }
            sides::discard();
            assert(!field::capture(shape.cpu,true));
            assert(at1_qmap_atlas::route_side(shape.cpu,true)==visible);
            assert(!sides::pending.count);
        };
        check({0,100,0,-100},{0,0,100,300},true); // concave contour
        check({0,100,0,100},{0,0,100,0},true);    // only first triangle
        check({0,100,50,100},{0,0,0,100},true);   // only second triangle
        check({0,100,0,0},{0,0,100,0},true);      // overlapping triangles
        check({0,50,100,150},{0,50,100,150},false); // zero area, nonempty bounds
    }

    Owner s(50,0x1b,128,true);
    put(s.row+2,std::int16_t{-1});
    assert(!field::capture(s.cpu,true));
    put(s.row+2,std::int16_t{98});
    for (unsigned i=0;i<4;++i)
        put(s.sp+160+16*i,s.x_origin-3300+(i&1)*100); // past the wide left edge
    assert(!field::capture(s.cpu,true));

    // The same native owner works after descriptor, record and handle
    // relocation. There is no scene-address or exact-record admission path.
    for (bool left : {false,true}) for (unsigned handle : {41u,2277u,4096u}) {
        Owner d(50,0x1b,256,left);
        constexpr unsigned descriptor=0xc000, row=0xd000, reference=0xe000;
        std::memcpy(g_ram+descriptor,g_ram+d.descriptor,16);
        std::memcpy(g_ram+row,g_ram+d.row,20);
        put(d.slot,descriptor); put(descriptor,row); put(descriptor+8,std::int16_t{0});
        const auto table=0xadeae0u+handle*320u;
        std::memcpy(g_ram+table,g_ram+d.table,320);
        put(row,std::uint16_t(handle)); put(d.data+64,std::uint16_t(handle));
        put(d.data+73,0x80402010u); // the light's RGB, independent of base fog
        put(0xd10dd0,reference);
        for (unsigned i=0;i<3;++i) put(reference+64+4*i,0u);
        put(d.lights,std::bit_cast<unsigned>(300.f));
        put(d.lights+4,0u); put(d.lights+8,0u);
        put(d.lights+16,std::uint8_t{20}); put(d.lights+18,std::uint8_t{10});
        put(d.lights+19,std::uint8_t{1});
        const auto shaded=field::capture(d.cpu,true);
        assert(shaded && shaded->quad.fog_color==0x402010 && shaded->quad.fog!=0x78);
        sides::discard();
        assert(at1_qmap_atlas::route_side(d.cpu,true) && !sides::pending.count);
        assert(stage_capture_for_transport(d.cpu,true));
        assert(sides::pending.count==1 && sides::pending.quads[0].fog==shaded->quad.fog);
        assert(sides::pending.quads[0].fog_color==shaded->quad.fog_color);
        assert(sides::pending.quads[0].rgba==0x80808080u);
        // Unknown callbacks cannot be replaced by white/no-fog defaults,
        // even on the former exact D007 handle.
        put(d.fog_callback,4u);
        sides::discard(); at1_qmap_atlas::route_side(d.cpu,true);
        assert(!field::capture(d.cpu,true) && sides::pending.count==0);
        put(d.lights+19,std::uint8_t{0});
        put(d.data+72,std::uint8_t{255});
        assert(!field::capture(d.cpu,true)); // an unknown callback could change intensity
        put(d.fog_callback,0x135bdcu);
        const auto no_contribution=field::capture(d.cpu,true);
        assert(no_contribution && no_contribution->quad.fog==255);
        put(d.data+72,std::uint8_t{0x78}); put(d.fog_callback,0u);
        const auto unlit=field::capture(d.cpu,true);
        assert(unlit && unlit->quad.fog==0x78 && unlit->quad.fog_color==0x123456);
    }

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

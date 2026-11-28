#pragma once

#include "at1_geometry.hpp"
#include "at1_qmap_atlas.hpp"

namespace ps2::at1_qmap_atlas {
// Type-50 Qmap sprite's single PACKED tag. Its two UV and one TEX0 QWs
// overwrite all three ignored high halves on every stock invocation. Carry
// source identity there: no new QW, no shifted setup/draw or bank rollover.
inline constexpr std::uint64_t sprite_tag=0x60bb400000008001ull;
inline constexpr unsigned sprite_packet_bytes=7*16;
inline constexpr std::uint32_t sprite_marker=0x51534d31; // Qmap sprite motion v1

inline constexpr std::uint64_t sprite_registers(unsigned ctx) noexcept {
    return (0xffffffffff434361ull + 16u*ctx);
}
inline constexpr std::uint64_t sprite_header(unsigned ctx) noexcept {return sprite_tag|(std::uint64_t(ctx)<<56);}

// At the real render parser's complete ordinary tag, never when these words
// happen to be image data or a partial run. Geometry fields retain the stock
// source's 12.4/10.4 representation; decoding them does not read GS RAM.
inline std::optional<at1_geometry::Draw> sprite_draw(const std::uint8_t *p,unsigned ctx) noexcept {
    using atlas_dma::word;
    if(word<std::uint32_t>(p+24)!=sprite_marker)return {};
    const auto lifetime=word<std::uint64_t>(p+72),part=word<std::uint64_t>(p+40);
    if((part&0xff00000000000000ull)!=sprite_namespace || !(lifetime&UINT32_MAX) ||
       !atlas_dma::current(lifetime>>32))return {};
    at1_geometry::Draw d{};
    d.motion_part=part; d.motion_lifetime=lifetime;
    d.header={0x176u|(ctx<<9),word<std::uint64_t>(p+16),word<float>(p+28),
              at1_geometry::world|at1_geometry::source_plane,2,unsigned(at1_geometry::Family::qmap),{}};
    const auto rgba=unsigned(p[0])|(unsigned(p[4])<<8)|(unsigned(p[8])<<16)|(unsigned(p[12])<<24);
    for(unsigned i=0;i<2;++i) {
        const auto *uv=p+32+32*i;
        const auto *xyz=uv+16;
        if(word<std::uint32_t>(xyz+12)&0x8000u)return {}; // ADC is not a drawable source
        d.vertices[i]={float(word<std::uint16_t>(xyz))/16.f,float(word<std::uint16_t>(xyz+4))/16.f,
            (word<std::uint32_t>(xyz+8)>>4)&0xffffffu,rgba,float(word<std::uint16_t>(uv)&0x3fffu),
            float(word<std::uint16_t>(uv+4)&0x3fffu),1.,unsigned((word<std::uint32_t>(xyz+12)>>4)&255u)};
    }
    if(!at1_geometry::valid(d))return {};
    return d;
}

// Emitting fallthrough only, after the last stock store at 15C324. The
// writer's authenticated stack owns attributes and projected corners; the
// texture load, palette, cursor, QWC charge and budget have already run.
inline void written_sprite(const Cpu &c) noexcept {
    constexpr auto family=motion_ingress::Family::qmap_sprite;
    motion_ingress::ee.hit(family,motion_ingress::Step::writer);
    if(!at1_geometry::consumer || g_watch_on)return;
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto get=[ram](unsigned a){return word<std::uint32_t>(ram+a);};
    const auto range=[](unsigned a,unsigned n){return a && a<=kRamSize-n;};
    const auto sp=c.r[29].w[0], data=c.r[16].w[0], chart=c.r[17].w[0], display=c.r[18].w[0];
    if(!range(sp,192) || (sp&15u) || !range(chart,4) || get(chart)!=display ||
       word<std::uint64_t>(ram+sp+184)!=0x15f79cu || !field_visibility::writer_context(display))return;
    const auto slot=get(sp+160);
    const auto owner=source(slot,data,true);
    if(!owner || !source_cell(*owner))return;
    motion_ingress::ee.hit(family,motion_ingress::Step::owned);
    const auto table=0xadeae0u+owner->handle*320u;
    const auto ctx=ram[data+35];
    if(ctx>1 || !range(table,320))return;
    const auto bank=get(display+4), end=get(display);
    if(end-bank<sprite_packet_bytes)return;
    const auto at=end-sprite_packet_bytes;
    const auto *packet=bank>=kScratchpadBase?PS2_SPR+(at-kScratchpadBase):ram+at;
    if(word<std::uint64_t>(packet)!=sprite_header(ctx) || word<std::uint64_t>(packet+8)!=sprite_registers(ctx) ||
       std::memcmp(packet,ram+sp+16*ctx,16) || std::memcmp(packet+16,ram+sp+128,16) ||
       word<std::uint64_t>(packet+32)!=word<std::uint64_t>(ram+table+32) || word<std::uint64_t>(packet+40))return;
    for(unsigned i=0;i<2;++i) {
        const auto uv=sp+64+16*i, xyz=sp+96+16*i;
        if(std::memcmp(packet+48+32*i,ram+uv,16) || std::memcmp(packet+64+32*i,ram+xyz,16) ||
           word<std::uint64_t>(ram+uv+8) || get(xyz)>0xffff || get(xyz+4)>0xffff ||
           get(xyz+8)>0xffffff0 || get(xyz+12)>0xff0)return;
    }
    const auto scale=::at1::camera::active_x_scale();
    if(!std::isfinite(scale) || scale<=0 || scale>1)return;
    const auto row=unsigned(owner->row-ram);
    const auto life=atlas_dma::sprite_lifetimes::bind({slot,get(slot),row,data,chart});
    if(!life)return;
    const auto part=sprite_namespace|(std::uint64_t(row)<<25)|slot;
    st64(at+56,part);
    st64(at+88,life);
    st64(at+40,std::uint64_t(sprite_marker)|(std::uint64_t(std::bit_cast<std::uint32_t>(scale))<<32));
    motion_ingress::ee.hit(family,motion_ingress::Step::stamped);
}

// A compact rectangle has two independent authored endpoints and one
// original XY/UV/XYZF register pair. Seal only its complete in-order packet;
// the renderer verifies the camera projection before owning its kick.
template<unsigned Kind>
inline void written_rect(const Cpu &c) noexcept {
    static_assert(Kind==2 || Kind==4);
    constexpr auto family=motion_ingress::Family::qmap_sprite;
    constexpr auto return_pc=Kind==2 ? 0x15f7c4u : 0x15f7ecu;
    const auto sp=c.r[29].w[0];
    if(!quad_source::camera_enabled() || !field_camera::span(sp,192) || (sp&15u) || g_watch_on)return;
    const auto *receipt=quad_source::take(sp);
    if(!receipt || receipt->value.kind!=scene_source::qmap_rectangle)return;
    motion_ingress::ee.hit(family,motion_ingress::Step::writer);
    using atlas_dma::word;
    const auto *ram=PS2_RAM;
    const auto get=[ram](unsigned a){return word<unsigned>(ram+a);};
    const auto data=c.r[16].w[0], chart=c.r[17].w[0], display=c.r[18].w[0];
    if(receipt->data!=data || receipt->context!=chart || receipt->slot!=get(sp+160) ||
       word<std::uint64_t>(ram+sp+184)!=return_pc || !field_camera::span(chart,4) || get(chart)!=display ||
       !field_visibility::writer_context(display) ||
       std::memcmp(receipt->value.local.data(),ram+sp+32,32))return;
    const auto owner=source(receipt->slot,data,true,Kind);
    if(!owner)return;
    const auto table=0xadeae0u+owner->handle*320u;
    const auto ctx=ram[data+23];
    if(ctx>1 || !field_camera::span(table,320))return;
    const auto bank=get(display+4), end=get(display);
    if(end-bank<sprite_packet_bytes)return;
    const auto at=end-sprite_packet_bytes;
    const auto *packet=bank>=kScratchpadBase?PS2_SPR+(at-kScratchpadBase):ram+at;
    if(word<std::uint64_t>(packet)!=sprite_header(ctx) || word<std::uint64_t>(packet+8)!=sprite_registers(ctx) ||
       std::memcmp(packet,ram+sp+16*ctx,16) || std::memcmp(packet+16,ram+sp+128,16) ||
       word<std::uint64_t>(packet+32)!=word<std::uint64_t>(ram+table+32) || word<std::uint64_t>(packet+40))return;
    for(unsigned i=0;i<2;++i) {
        const auto uv=sp+64+16*i, xyz=sp+96+16*i;
        if(std::memcmp(packet+48+32*i,ram+uv,16) || std::memcmp(packet+64+32*i,ram+xyz,16) ||
           word<std::uint64_t>(ram+uv+8) || get(uv)>0x3fffu || get(uv+4)>0x3fffu ||
           get(xyz)>0xffffu || get(xyz+4)>0xffffu || get(xyz+8)>0xffffff0u || get(xyz+12)>0xff0u)return;
    }
    const auto scale=::at1::camera::active_x_scale();
    if(!std::isfinite(scale) || scale<=0 || scale>1)return;
    const auto slot=receipt->slot,row=unsigned(owner->row-ram);
    const auto life=atlas_dma::sprite_lifetimes::bind({slot,get(slot),row,data,chart});
    const auto part=sprite_namespace|(std::uint64_t(row)<<25)|slot;
    if(!life || receipt->identity.lifetime!=life || receipt->identity.part!=part)return;
    atlas_dma::Proof proof{};
    proof.motion={part,life};proof.source=receipt->value;proof.rectangle_scale=scale;
    motion_ingress::ee.hit(family,motion_ingress::Step::owned);
    if(atlas_dma::stage_rect(display,at,std::span<const std::uint8_t,sprite_packet_bytes>(packet,sprite_packet_bytes),proof))
        motion_ingress::ee.hit(family,motion_ingress::Step::stamped);
}

// After material resolution and reservation, publish the original sprite or
// quad PACKED tag. The existing ordered register/texture transport stays
// authoritative. The ordinary isolated bank needs no cursor rereads between
// stores, while debugger and aliased layouts retain exact guest write order.
template<bool Quad,unsigned HandleOffset=Quad ? 64 : 32>
inline void emit_qmap_packet(Cpu &c) {
    auto &r=c.r;
    const auto sp=r[29].w[0], display=r[Quad ? 17 : 18].w[0];
    set32(r[15],r[15].w[0]<<4);
    set32(r[15],sp+r[15].w[0]);
    auto cursor=ld32(display);
    set32(r[14],cursor);
    constexpr auto packet_bytes=Quad ? atlas_dma::quad_bytes : sprite_packet_bytes;
    const bool ram=cursor<=kRamSize-packet_bytes;
    const bool spr=cursor>=kScratchpadBase &&
        cursor-kScratchpadBase<=kScratchpadSize-packet_bytes;
    const bool isolated=!(cursor&15u) && (ram || spr) && !g_watch_on &&
        (display>=cursor+packet_bytes || std::uint64_t(display)+4<=cursor);
    const auto read_cursor=[&] {return isolated ? cursor : ld32(display);};
    const auto advance=[&](unsigned from,unsigned bytes) {
        cursor=from+bytes;
        set32(r[15],cursor);
        st32(display,cursor);
    };

    ld128(r[15].w[0]&~15u,r[15]); // original context header
    st128(r[14].w[0]&~15u,r[15]);
    set32(r[14],read_cursor()); advance(r[14].w[0],16);
    ld128((sp+(Quad ? 224u : 128u))&~15u,r[15]);
    st128((r[14].w[0]+16u)&~15u,r[15]);
    set32(r[13],read_cursor()); advance(r[13].w[0],16);

    r[14].sd[0]=std::int16_t(ld16(r[16].w[0]+HandleOffset));
    set32(r[15],320);
    mmi::mult(c,0,r[14].w[0],r[15].w[0]);
    r[14].d[0]=c.lo.d[0];
    set32(r[15],0xadeae0);
    set32(r[14],r[14].w[0]+r[15].w[0]);
    r[15].d[0]=ld64(r[14].w[0]+32);
    st64(r[13].w[0]+16,r[15].d[0]);

    set32(r[14],read_cursor()); advance(r[14].w[0],8);
    st64(r[14].w[0]+8,0);
    set32(r[14],read_cursor()); advance(r[14].w[0],8);
    constexpr std::array<unsigned,Quad ? 8 : 4> slots=[] {
        if constexpr(Quad) return std::array<unsigned,8>{96,160,112,176,128,192,144,208};
        else return std::array<unsigned,4>{64,96,80,112};
    }();
    for(unsigned i=0;i<slots.size();++i) {
        ld128((sp+slots[i])&~15u,r[15]);
        st128((r[14].w[0]+(i ? 16u : 8u))&~15u,r[15]);
        if(i+1<slots.size()) {
            set32(r[14],read_cursor());
            advance(r[14].w[0],16);
        }
    }
    advance(read_cursor(),16);
}

inline void emit_sprite_packet(Cpu &c) { emit_qmap_packet<false>(c); }
inline void emit_quad_packet(Cpu &c) { emit_qmap_packet<true>(c); }
}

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
inline constexpr std::uint64_t sprite_namespace=0x51ull<<56;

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

}

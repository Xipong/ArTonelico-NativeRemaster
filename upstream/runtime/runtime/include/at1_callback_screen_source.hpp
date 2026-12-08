#pragma once
#include "at1_capture_source.hpp"
#include "at1_screen_source.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/generated.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::callback_screen_source {
// These compact source authors are reachable through menu and display
// callbacks. Their input records own the positions, colors and image index.
struct Witness {unsigned first,last,hash;};
inline constexpr Witness witnesses[]{
    {0x110080,0x1102f4,0x195c81a4},
    {0x1115e8,0x111788,0x2f2d4ab9},
    {0x94b470,0x94b480,0xc06b7e88},
    {0x94b500,0x94b520,0x61887d09},
};
static_assert([] {
    constexpr auto proof=source_memory_revision::Proof::callback_screen;
    for(const auto &w:witnesses)
        if(!(w.first<0x800000 ? source_memory_revision::covers_code(proof,w.first,w.last-w.first) :
                               source_memory_revision::covers_data(proof,w.first,w.last-w.first)))return false;
    return true;
}());
inline void authenticate() {
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),source_memory_revision::Proof::callback_screen),[]{
        for(const auto &w:witnesses) {
            unsigned hash=2166136261u;
            for(unsigned at=w.first;at<w.last;++at)hash=(hash^PS2_RAM[at])*16777619u;
            if(hash!=w.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Callback screen source changed");
}
[[noreturn]] inline void retired() {throw std::runtime_error("Retired callback screen continuation");}
inline unsigned address(unsigned at,unsigned size) {
    at=ram_address::offset(at);
    if(!at || at>kRamSize-size)throw std::runtime_error("Invalid callback screen record");
    return at;
}
inline void texture(screen_source::Draw &draw,unsigned index) {
    if(index==4) {at1_capture_source::texture(draw);return;}
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    if(index>(kRamSize-first-stride)/stride)throw std::runtime_error("Invalid callback image index");
    const auto descriptor=first+index*stride;const auto policy=ld64(descriptor+32);
    draw.texture.tex0=policy&scene_source::material_texture_fields;
    if(index==2 || index==3) {
        draw.texture.surface=at1_display_source::texture_descriptor(index).value;
        draw.surface_lease=at1_display_source::owner.current();
    } else {
        draw.texture.image=at1_texture_manager::image_source(descriptor);
        draw.texture.palette=at1_texture_manager::palette_source(descriptor,policy);
    }
    if(!::at1::hud_source::valid(draw.texture) || (draw.texture.surface && !draw.surface_lease))
        throw std::runtime_error("Callback image has no native owner");
}
inline void publish(Cpu &c,screen_source::Draw &draw) {
    authenticate();draw.frame=::at1::hud_source::source_frame();
    const auto submit=screen_source::submit.load(std::memory_order_acquire);
    if(!submit || !submit(c,draw))throw std::runtime_error("Callback source draw was not accepted");
}
inline std::uint64_t signed32(unsigned value) {return std::uint64_t(std::int64_t(std::int32_t(value)));}
inline void rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],26);
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::rectangle;
    draw.textured=true;draw.blend=true;draw.fixed_uv=true;draw.count=2;
    texture(draw,unsigned(std::int32_t(std::int16_t(ld16(record+4)))));
    const auto origin_u=ld32(c.r[28].w[0]-32056),origin_v=ld32(c.r[28].w[0]-32052);
    for(unsigned i=0;i<2;++i) {
        const auto at=record+10*i;
        const auto u=(unsigned(std::int32_t(std::int16_t(ld16(at+6))))<<4)+origin_u;
        const auto v=(unsigned(std::int32_t(std::int16_t(ld16(at+8))))<<4)+origin_v;
        // The source uses signed OR composition: a negative U or position
        // deliberately contributes its upper bits to the following field.
        const auto uv=signed32(u)|(signed32(v)<<16);
        const auto x=unsigned(std::int32_t(std::int16_t(ld16(at+10)))+1728);
        const auto y=unsigned(std::int32_t(std::int16_t(ld16(at+12)))+1824);
        const auto z=unsigned(std::int32_t(std::int16_t(ld16(at+14))));
        const auto xyz=(signed32(x)<<4)|(signed32(y)<<20)|(signed32(z)<<32);
        auto &out=draw.vertices[i];out.x=xyz&65535;out.y=xyz>>16&65535;out.z=xyz>>32;
        out.rgba=ld32(record);out.u=uv&16383;out.v=uv>>16&16383;out.q=0.f;
    }
    publish(c,draw);
}
inline void line(Cpu &c,bool antialias) {
    const auto record=address(c.r[5].w[0],64);
    if(record&15u)throw std::runtime_error("Unaligned callback line source");
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::lines;
    draw.count=2;draw.smooth=true;draw.blend=true;draw.antialias=antialias;draw.fixed_uv=false;
    for(unsigned i=0;i<2;++i) {
        const auto at=record+32*i;auto &out=draw.vertices[i];
        for(unsigned j=0;j<4;++j)out.rgba|=(ld32(at+4*j)&255)<<(8*j);
        out.x=ld32(at+16)&65535;out.y=ld32(at+20)&65535;out.z=ld32(at+24);
    }
    draw.material_only=(ld32(record+60)&32768)!=0;
    publish(c,draw);c.budget-=48;c.pc=c.r[31].w[0];
}
} // namespace ps2::callback_screen_source

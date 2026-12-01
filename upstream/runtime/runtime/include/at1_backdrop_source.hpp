#pragma once

#include "at1_display_source.hpp"
#include "at1_backdrop_layout.hpp"
#include "at1_tim2_transfer.hpp"
#include <atomic>
#include <vector>

namespace ps2::at1_backdrop_source {
using namespace ::at1::backdrop;

struct SurfaceImage {
    ::at1::display_resources::Lease resources;
    ::at1::display_resources::SurfaceId target;
    unsigned width{},height{};
    std::span<const std::uint8_t> rgb;
    bool valid() const noexcept {
        return resources && target && (target==resources->colors[0] || target==resources->colors[1]) &&
            width==resources->spec.width && height==resources->spec.height &&
            rgb.size()==std::size_t(width)*height*3;
    }
};
using SurfaceSubmit=bool (*)(Cpu &,const SurfaceImage &);
inline std::atomic<SurfaceSubmit> surface_submit{};

inline void require_source() {
    constexpr auto proof=source_memory_revision::Proof::backdrop_source;
    static_assert(source_memory_revision::covers_code(proof,0x134590,0x340));
    static_assert(source_memory_revision::covers_code(proof,0x133bf8,0x29c));
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[] {
        unsigned hash=2166136261u;
        for(unsigned i=0;i<0x340;++i)hash=(hash^PS2_RAM[0x134590+i])*16777619u;
        if(hash!=0x6cfad859u)return false;
        hash=2166136261u;
        for(unsigned i=0;i<0x29c;++i)hash=(hash^PS2_RAM[0x133bf8+i])*16777619u;
        return hash==0x101b0adbu;
    }))throw std::runtime_error("Native backdrop source changed");
}
inline unsigned pixels(unsigned offset,unsigned bytes) {
    const auto base=ram_address::offset(ld32(0x58e058));
    if(!base || (base&15u) || std::uint64_t(base)+offset+bytes>kRamSize)
        throw std::runtime_error("Native backdrop image exceeds source RAM");
    return base+offset;
}
inline std::vector<std::uint8_t> linear_image(unsigned address,unsigned rows,unsigned stride) {
    std::vector<std::uint8_t> result(std::size_t(stride)*rows*3);
    for(unsigned row=0;row<rows;++row) {
        for(unsigned column=0;column<columns;++column) {
            const auto tile_index=(row/tile)*columns+column;
            const auto source=address+tile_index*tile_bytes+(row%tile)*tile*3;
            std::memcpy(result.data()+(std::size_t(row)*stride+column*tile)*3,PS2_RAM+source,tile*3);
        }
        for(unsigned x=width;x<stride;++x)
            std::memcpy(result.data()+(std::size_t(row)*stride+x)*3,
                        result.data()+(std::size_t(row)*stride+width-1)*3,3);
    }
    return result;
}

// Replaces only the shared author's IMAGE call. The original sprite writer
// retains the authored tint, alpha, shift, clipping and ordered blend state.
// The material at descriptor 1 names this immutable revision; no address
// lookup connects the source image to the following draw.
inline void publish_band(Cpu &c,unsigned band,bool old) {
    require_source();
    if(band>=height/band_height || c.r[18].w[0]!=display)
        throw std::runtime_error("Native backdrop band operands changed");
    const auto address=pixels((old?old_offset:current_offset)+band*width*band_height*3,
                              width*band_height*3);
    const auto tex0=ld64(descriptor+32);
    const auto view_width=1u<<unsigned((tex0>>26)&15u);
    const auto view_height=1u<<unsigned((tex0>>30)&15u);
    if(((tex0>>20)&63u)!=1 || view_width<width || view_width>2048 || view_height!=band_height)
        throw std::runtime_error("Native backdrop material extent changed");
    const auto image=linear_image(address,band_height,view_width);
    const at1_tim2_transfer::Upload value{{descriptor,0,0},view_width,band_height,1,image};
    const auto submit=at1_tim2_transfer::submit.load(std::memory_order_acquire);
    if(!value.valid() || !submit || !submit(c,display,value))
        throw std::runtime_error("Native backdrop image publication failed");
    c.r[2].d[0]=0;
}

// Neutral full-image branch writes the display color directly. Source bank
// zero selected the second display color, while bank one selected the first;
// preserve that authored selection without decoding a framebuffer address.
inline void publish_surface(Cpu &c) {
    require_source();
    if(c.r[16].w[0]!=display)
        throw std::runtime_error("Native backdrop display owner changed");
    const auto resources=at1_display_source::owner.current();
    if(!resources || resources->object!=display ||
       resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire))
        throw std::runtime_error("Native backdrop has no display lifetime");
    const auto bank=(ld32(display+32)&1u)^1u;
    const auto image=linear_image(pixels(current_offset,width*height*3),height,width);
    const SurfaceImage value{resources,resources->colors[bank],width,height,image};
    const auto submit=surface_submit.load(std::memory_order_acquire);
    if(!value.valid() || !submit || !submit(c,value))
        throw std::runtime_error("Native backdrop surface publication failed");
    c.r[2].d[0]=0;
}
}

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
    struct Span {unsigned first,bytes,hash;};
    static constexpr Span spans[]{
        {0x109f70,0xf4,0x89eeeb51},
        {0x133b5c,0x4e4,0x1a1d13e7}, {0x13427c,0x104,0x7693cc7b},
        {0x134590,0x340,0x6cfad859}, {0x134c34,0xfc,0xade2e3f3},
        {0x13520c,0x268,0x947f08b1},
    };
    static_assert([] {
        for (const auto s:spans) {
            if(!source_memory_revision::covers_code(proof,s.first,s.bytes))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[] {
        for(const auto s:spans) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<s.bytes;++i)hash=(hash^PS2_RAM[s.first+i])*16777619u;
            if(hash!=s.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native backdrop source changed");
}
inline unsigned pixels(unsigned offset,unsigned bytes) {
    const auto base=ram_address::offset(ld32(0x58e058));
    if(!base || (base&15u) || std::uint64_t(base)+offset+bytes>kRamSize)
        throw std::runtime_error("Native backdrop image exceeds source RAM");
    return base+offset;
}

// Descriptor 1 is an image owner. Its source format, extent and sampling
// policy remain CPU values; no graphics allocation or IMAGE envelope exists.
// The fourteen mutable sprite records retain the original arithmetic exactly.
inline void initialize(Cpu &c) {
    require_source();
    constexpr unsigned state=0xc3ee20,records=state+32;
    constexpr std::uint64_t policy=(1ull<<20)|(10ull<<26)|(5ull<<30)|(1ull<<34)|(1ull<<61);
    st16(descriptor+8,1);st16(descriptor+10,0);st16(descriptor+16,0);
    st16(descriptor+18,10);st16(descriptor+20,5);
    st16(descriptor+22,width);st16(descriptor+24,band_height);
    st64(descriptor+32,policy);
    for(unsigned offset=84;offset<=100;offset+=4)st32(descriptor+offset,0);
    const auto x=ld32(state+20),y=ld32(state+24);
    for(unsigned band=0;band<height/band_height;++band) {
        const auto record=records+band*96;
        for(unsigned i=0;i<4;++i)st32(record+i*4,128);
        st32(record+16,8);st32(record+20,8);st32(record+24,0);st32(record+28,0);
        st32(record+32,(x+1728u)<<4);st32(record+36,(y+band*32u+1824u)<<4);
        st32(record+40,0);st32(record+44,0);
        st32(record+48,10248);st32(record+52,520);st32(record+56,0);st32(record+60,0);
        st32(record+64,(x+2368u)<<4);st32(record+68,(y+band*32u+1856u)<<4);
        st32(record+72,0);st32(record+76,0);st32(record+80,1);
    }
    c.budget-=22+(height/band_height)*32+5;c.pc=c.r[31].w[0];
}

inline void release(Cpu &c) {
    require_source();
    const auto consume=at1_tim2_transfer::retire.load(std::memory_order_acquire);
    if(!consume)throw std::runtime_error("Native backdrop retirement is not installed");
    at1_tim2_transfer::invalidate(descriptor);
    consume(c,descriptor);
}

// 134304 packs all decoded macroblocks in place. Forward compaction is safe:
// each RGB destination precedes its RGBA source, including tile boundaries.
// The source's CPU image allocation and optional artwork edit precede this.
inline void pack_rgb(Cpu &c) {
    require_source();
    constexpr unsigned count=width*height;
    const auto address=pixels(current_offset,count*4);
    if(ram_address::offset(c.r[4].w[0])!=address)
        throw std::runtime_error("Native backdrop decoded image owner changed");
    note_ram_write(address,count*3);
    for(unsigned i=0;i<count;++i) {
        const auto *from=PS2_RAM+address+i*4;
        auto *to=PS2_RAM+address+i*3;
        const auto r=from[0],g=from[1],b=from[2];
        to[0]=r;to[1]=g;to[2]=b;
    }
    // Charge the original 13427C pixel packer; removed transport has no work.
    c.budget-=(width*height/(tile*tile))*(64*29+5);c.pc=c.r[31].w[0];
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
    if(!at1_tim2_transfer::publish(c,display,value))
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

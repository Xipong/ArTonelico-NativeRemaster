#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_tim2_transfer.hpp"
#include "source_memory_revision.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace ps2::renderer::at1_fmv {

// The decoded movie is one immutable image revision. Descriptor 6 belongs to
// this author; its original columns all retain that same image. All records
// of the real CT32 author use this path, including alternate-alpha and VM
// players. No graphics allocation or IMAGE packet identifies the resource.
inline constexpr unsigned image_descriptor=0xadeae0+6*320;

// The runtime applies a previously admitted subtitle track to the owned
// decoded value. It never selects a different movie or reads a video file here.
void decorate_native_frame(Frame &frame);

inline void require_native_source() {
    constexpr auto proof=source_memory_revision::Proof::movie_source;
    struct Code {unsigned begin,end,hash;};
    constexpr Code codes[]{
        {0x14cc18,0x14d5d8,0x3b1014f3},
        {0x109f70,0x10a064,0x89eeeb51},
        {0x10d288,0x10d3b4,0xaa57f488},
        {0x182cb8,0x182e68,0x6ee711f3},
    };
    static_assert([=] {
        for(const auto &code:codes) {
            if(!source_memory_revision::covers_code(proof,code.begin,code.end-code.begin))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[&] {
        for(const auto &code:codes) {
            unsigned hash=2166136261u;
            for(unsigned i=code.begin;i<code.end;++i)hash=(hash^PS2_RAM[i])*16777619u;
            if(hash!=code.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native movie image source changed");
}

namespace native {
struct Image {
    const Cpu *cpu{};
    unsigned loop{},object{};
    Frame frame{};
    std::vector<std::uint32_t> pixels;
};
inline thread_local Image image;
inline bool span(unsigned address,std::uint64_t bytes) noexcept {
    return address && address<=kRamSize && bytes<=kRamSize-address;
}
inline void retire(Cpu &c) {
    const auto consume=at1_tim2_transfer::retire.load(std::memory_order_acquire);
    if(!consume)throw std::runtime_error("Native movie image retirement is unavailable");
    at1_tim2_transfer::invalidate(image_descriptor);
    consume(c,image_descriptor);
}
}

// 14D480 owns the movie's CT32 descriptor. The former 182CB8/182CE8
// calls allocated a GS slot, authored an unused IMAGE setup and copied its
// address into TEX0. Keep only the material's declared extent and format.
// Descriptor 6 is native-owned until the next complete movie publication.
inline void initialize_native_descriptor(Cpu &c) {
    require_native_source();
    const auto loop=source::physical(c.r[30].w[0]);
    const auto height=c.r[21].w[0],display=source::physical(c.r[20].w[0]);
    if(!native::span(loop,208) || display!=0xade9c0 || !height || height>2048)
        throw std::runtime_error("Invalid native movie descriptor source");
    const auto th=std::bit_width(height-1);
    const auto tex0=(1ull<<14)|(6ull<<26)|(std::uint64_t(th)<<30)|(1ull<<34)|(1ull<<61);
    st32(loop,6);st32(loop+4,0);st32(loop+8,64);st32(loop+12,height);
    st32(loop+16,display);st16(loop+20,0);st64(loop+24,tex0);
    // No guest graphics slot is owned or marked. The shared record writer
    // bypasses its residency prelude only for this authenticated source call.
    st32(image_descriptor,~0u);st32(image_descriptor+4,~0u);
    st16(image_descriptor+8,0);st16(image_descriptor+10,0);
    st16(image_descriptor+12,0);st16(image_descriptor+14,0);
    st16(image_descriptor+16,0);st16(image_descriptor+18,6);
    st16(image_descriptor+20,th);st16(image_descriptor+22,64);
    st16(image_descriptor+24,height);st16(image_descriptor+26,0);
    st64(image_descriptor+32,tex0);
    for(unsigned at=84;at<=100;at+=4)st32(image_descriptor+at,0);
}

// The actual movie caller enters 111844 with an already published complete
// image and translated source geometry. Its saved return PC identifies the
// author, never a movie table entry or a renderer-side packet pattern. A save
// restored in this writer needs only source registers/RAM and the native
// resource table; no transient C++ flag is required.
inline bool prepare_record_sprite(Cpu &c) {
    if(c.r[31].w[0]!=0x14d554)return false;
    require_native_source();
    const auto loop=source::physical(c.r[30].w[0]),record=source::physical(c.r[17].w[0]);
    const auto width=c.r[22].w[0];
    // 111844 has saved the caller's column index in its own prologue.
    const auto stack=source::physical(c.r[29].w[0]);
    if(!native::span(stack,48) || !native::span(loop,208) || !native::span(record,96) ||
       !width || width>=2048 || (width&15u))
        throw std::runtime_error("Native movie sprite lost its source stack");
    const auto column=ld32(stack+24);
    if(column>=width/16 || record!=source::physical(ld32(loop+40))+column*96 ||
       ld32(record+80)!=6 || source::physical(c.r[4].w[0])!=ld32(loop+16) ||
       ld32(image_descriptor)!=~0u || ld16(image_descriptor+16) ||
       (1u<<unsigned(ld64(image_descriptor+32)>>26&15u))!=std::max(64u,std::bit_ceil(width+1u)))
        throw std::runtime_error("Native movie sprite lost its owned material");
    c.r[16].d[0]=c.r[4].d[0];
    c.r[15].sd[0]=static_cast<std::int32_t>(ld32(c.r[16].w[0]+48));
    return true;
}

// 14D4B0, after the source has constructed its local descriptor and before
// the first column. Copy the complete current decoder result once. The
// decoder may reuse that RAM immediately after this owner returns.
inline void begin_native(Cpu &c) {
    require_native_source();
    auto &out=native::image;
    const auto loop=source::physical(c.r[30].w[0]),object=source::physical(c.r[19].w[0]);
    const auto width=c.r[22].w[0],source_height=c.r[18].w[0],transfer_height=c.r[21].w[0];
    if(!native::span(loop,208) || !native::span(object,420) || width>2048 || source_height>2048 ||
       transfer_height>source_height || (width&15u))
        throw std::runtime_error("Invalid native movie source extent");
    const auto decoded=source::physical(ld32(loop+32));
    if((width && source_height) && !native::span(decoded,std::uint64_t(width)*source_height*4))
        throw std::runtime_error("Native movie decoder pixels exceed source RAM");
    const auto clip=static_cast<std::int16_t>(ld16(0xade9f6));
    if(clip<=0)throw std::runtime_error("Invalid native movie source clipping height");
    const auto height=std::min(transfer_height,unsigned(clip));
    const auto tex0=ld64(image_descriptor+32);
    const auto view_height=1u<<unsigned((tex0>>30)&15u);
    if((tex0>>26&15u)!=6 || view_height>2048 || height>view_height || (tex0>>20&63u))
        throw std::runtime_error("Native movie descriptor extent changed");
    // Keep an edge texel beyond the meaningful width for fractional sampling
    // at a scaled movie's last column. Every declared texel is owned.
    const auto view_width=std::max(64u,std::bit_ceil(width+1u));
    if(view_width>2048 || (width && !height))
        throw std::runtime_error("Invalid native movie image extent");
    if(out.cpu!=&c || out.loop!=loop || out.object!=object)native::retire(c);
    out.cpu=&c;out.loop=loop;out.object=object;
    out.frame.pixels.resize(std::size_t(width)*height);
    for(unsigned column=0;column<width/16;++column)
        for(unsigned y=0;y<height;++y)
            std::memcpy(out.frame.pixels.data()+std::size_t(y)*width+column*16,
                        PS2_RAM+decoded+(std::size_t(column)*source_height+y)*64,64);
    out.frame.record=0;out.frame.subtitle_track=nullptr;
    out.frame.object=object;out.frame.picture=ld32(object+200);
    out.frame.source_rate=ld32(object+88);
    out.frame.source_picture=subtitles::source_picture(ld32(object+112),out.frame.source_rate);
    if(const auto *movie=source::supported_movie({PS2_RAM,kRamSize},loop,object,ld32(loop+192));movie &&
       width==movie->geometry.decoded_width() && height==movie->geometry.decoded_height()) {
        out.frame.record=movie->record;
        decorate_native_frame(out.frame);
    }
    if(!width)return;
    out.pixels.resize(std::size_t(view_width)*view_height);
    for(unsigned y=0;y<view_height;++y) {
        const auto *source=out.frame.pixels.data()+std::size_t(std::min(y,height-1))*width;
        auto *target=out.pixels.data()+std::size_t(y)*view_width;
        std::copy_n(source,width,target);
        std::fill(target+width,target+view_width,source[width-1]);
    }
    const at1_tim2_transfer::Upload value{{image_descriptor,0,0},view_width,view_height,0,
        {reinterpret_cast<const std::uint8_t *>(out.pixels.data()),out.pixels.size()*4}};
    if(!at1_tim2_transfer::publish(c,ld32(loop+16),value))
        throw std::runtime_error("Native movie image publication failed");
    st64(image_descriptor+32,(tex0&~(15ull<<26))|(std::uint64_t(std::bit_width(view_width)-1)<<26));
}

// 14D548, after the real 14D230 descriptor author. Keep all source geometry,
// RGBA, subtexel phase, vertical sampling and submission order; translate only
// the horizontal texture coordinates into the owned complete decoded image.
inline void bind_native_column(Cpu &c) {
    require_native_source();
    // The continuation uses only source registers/RAM and the published
    // resource. A restored CPU can resume between columns without retaining
    // an unserialized C++ capture scope.
    const auto loop=source::physical(c.r[30].w[0]),width=c.r[22].w[0],column=c.r[17].w[0];
    if(!native::span(loop,208) || width>=2048 || (width&15u) || column>=width/16)
        throw std::runtime_error("Native movie column lost its source owner");
    const auto view_width=std::max(64u,std::bit_ceil(width+1u));
    const auto tex0=ld64(image_descriptor+32);
    if((1u<<unsigned(tex0>>26&15u))!=view_width || (tex0>>20&63u))
        throw std::runtime_error("Native movie column lost its complete image view");
    const auto descriptor=source::physical(c.r[16].w[0]);
    if(descriptor!=source::physical(ld32(loop+40))+column*96 || !native::span(descriptor,96) ||
       ld32(descriptor+80)!=6 || ld32(descriptor+16)>8 ||
       ld32(descriptor+48)!=ld32(descriptor+16)+256)
        throw std::runtime_error("Native movie descriptor lost its source geometry");
    st32(descriptor+16,ld32(descriptor+16)+column*256);
    st32(descriptor+48,ld32(descriptor+48)+column*256);
}

inline void end_native(Cpu &c) {
    const auto width=c.r[22].w[0];
    if(!native::span(source::physical(c.r[30].w[0]),208) || width>=2048 ||
       (width&15u) || c.r[17].w[0]!=width/16)
        throw std::runtime_error("Native movie completion lost its source owner");
    // The movie owner, unlike its retired scratch allocation, spans decoded
    // frames. Keeping this one resource lets an unchanged picture retain its
    // native revision. New values and global descriptor reset revoke it while
    // already queued draws continue to own their immutable leases.
    native::image.frame.pixels.clear();
}

} // namespace ps2::renderer::at1_fmv

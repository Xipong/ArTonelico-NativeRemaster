#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_tim2_transfer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace ps2::renderer::at1_fmv {

// The decoded movie is one immutable image revision. Descriptor 6 belongs to
// this author; its original columns all retain that same image. All records
// of the real CT32 author use this path, including alternate-alpha and VM
// players. No graphics allocation or IMAGE packet identifies the resource.
inline constexpr unsigned image_descriptor=0xadeae0+6*320;

const subtitles::Movie *active_subtitles(unsigned record, unsigned picture, unsigned rate) noexcept;

namespace native {
struct Image {
    const Cpu *cpu{};
    unsigned loop{},object{};
    std::vector<std::uint32_t> pixels;
};
inline thread_local Image image;
using SubmitPixels=bool (*)(Cpu &,unsigned,const at1_tim2_transfer::Upload &,std::vector<std::uint32_t> &&);
inline std::atomic<SubmitPixels> submit_pixels{};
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
    if (!width) return;
    const auto rate=ld32(object+88);
    const auto picture=subtitles::source_picture(ld32(object+112),rate);
    const auto *movie=source::supported_movie([](std::uint32_t at,std::size_t size)
            -> std::span<const std::uint8_t> {
        if(!native::span(at,size))return {};
        return {ram_access_range(at,size),size};
    },loop,object,ld32(loop+192));
    const subtitles::Movie *track=nullptr;
    if (movie && width==movie->geometry.decoded_width() && height==movie->geometry.decoded_height())
        track=active_subtitles(movie->record,picture,rate);

    // Subtitle geometry uses the decoded extent. Both the decoder and the
    // compositor address rows in the final sampled image.
    out.pixels.resize(std::size_t(view_width)*view_height);
    // Each source column is a stack of 64-byte lines. Finish a short band
    // at a time so power-of-two destination rows do not evict one another.
    constexpr unsigned band_rows=8;
    for (unsigned top=0;top<height;top+=band_rows) {
        const auto rows=std::min(band_rows,height-top);
        for (unsigned column=0;column<width/16;++column) {
            const auto offset=(column*source_height+top)*64u;
            const auto *src=ram_access_range(decoded+offset,rows*64u);
            auto *dst=out.pixels.data()+std::size_t(top)*view_width+column*16;
            for (unsigned row=0;row<rows;++row)
                std::memcpy(dst+row*view_width,src+row*64,64);
        }
    }
    if (track)
        subtitles::apply(*track,movie->record,picture,rate,width,height,
                         std::span(out.pixels).first(std::size_t(view_width)*height),movie->card_outline,view_width);
    for (unsigned y=0;y<height;++y) {
        auto *row=out.pixels.data()+std::size_t(y)*view_width;
        std::fill(row+width,row+view_width,row[width-1]);
    }
    const auto *last=out.pixels.data()+std::size_t(height-1)*view_width;
    for (unsigned y=height;y<view_height;++y)
        std::copy_n(last,view_width,out.pixels.data()+std::size_t(y)*view_width);
    const at1_tim2_transfer::Upload value{{image_descriptor,0,0},view_width,view_height,0,
        {reinterpret_cast<const std::uint8_t *>(out.pixels.data()),out.pixels.size()*4}};
    // Transfer the image allocation to the render queue. Ordinary image
    // subscribers that only accept a borrowed view copy before returning.
    const auto submit=native::submit_pixels.load(std::memory_order_acquire);
    const auto display=ld32(loop+16);
    const bool published=submit ? at1_tim2_transfer::publish_with(c,display,value,
        [&](Cpu &cpu,unsigned owner,const auto &upload){return submit(cpu,owner,upload,std::move(out.pixels));})
        : at1_tim2_transfer::publish(c,display,value);
    if(!published)
        throw std::runtime_error("Native movie image publication failed");
    st64(image_descriptor+32,(tex0&~(15ull<<26))|(std::uint64_t(std::bit_width(view_width)-1)<<26));
}

// The decoder's 16-texel storage columns share one image. If every
// projected column boundary lies on the same affine line in fixed-point
// XY/UV space, the remaining image is a single screen rectangle. Coordinate
// wrap and fractional fixed-point advances retain their authored boundaries.
inline unsigned movie_rectangle_columns(unsigned column,unsigned count,std::uint32_t object,
                                       unsigned left,unsigned right,unsigned u) {
    const double advance=double(std::bit_cast<float>(ld32(object+412)))*256.;
    if (!(advance>=1. && advance<=65535.) || std::trunc(advance)!=advance) return 1;
    const auto step=unsigned(advance);
    const auto origin=std::int64_t(std::int32_t(ld32(object+404)+1728u))*16;
    const auto first=origin+std::int64_t(column)*step, end=origin+std::int64_t(count)*step;
    if (first<0 || end>65535 || first!=left || first+step!=right || u+count*256>16383) return 1;
    return count-column;
}

// 14D548 binds the portion starting at the current column. This also
// admits a checkpoint taken in the middle of an older movie frame.
inline void bind_native_column(Cpu &c) {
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
    const auto object=source::physical(c.r[19].w[0]);
    if (!native::span(object,420)) throw std::runtime_error("Invalid native movie transform");
    const auto left=ld32(descriptor+32),right=ld32(descriptor+64),u=ld32(descriptor+16);
    const auto columns=movie_rectangle_columns(column,width/16,object,left,right,u);
    st32(descriptor+16,u+column*256);
    st32(descriptor+48,u+(column+columns)*256);
    st32(descriptor+64,left+(right-left)*columns);
}

} // namespace ps2::renderer::at1_fmv

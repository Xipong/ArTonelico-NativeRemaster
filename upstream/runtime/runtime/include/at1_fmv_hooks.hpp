#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_tim2_transfer.hpp"

#include <algorithm>
#include <bit>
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
// A queued movie owns only meaningful pixels after subtitle composition.
// The renderer restores exactly the power-of-two view and edge texels on
// consumption. Never hand this compact payload to an ordinary image subscriber.
struct CompactPixels {
    at1_tim2_transfer::Upload layout;
    unsigned width{},height{};
    std::vector<std::uint32_t> words;
    bool valid() const noexcept {
        return layout.pixels.empty() &&
            layout.source==scene_source::ImageSource{image_descriptor,0,0} &&
            layout.format==0 && width && width<2048 && !(width&15u) && height &&
            layout.width==std::max(64u,std::bit_ceil(width+1u)) &&
            std::has_single_bit(layout.height) && layout.height<=2048 && height<=layout.height &&
            words.size()==std::uint64_t(width)*height &&
            layout.valid(std::uint64_t(layout.width)*layout.height*sizeof(std::uint32_t));
    }
};
using SubmitPixels=bool (*)(Cpu &,unsigned,CompactPixels &&);
inline std::atomic<SubmitPixels> submit_pixels{};
inline void expand_compact_pixels(std::vector<std::uint32_t> &pixels,unsigned width,unsigned height,
                                  unsigned view_width,unsigned view_height) {
    if(!width || !height || width>view_width || height>view_height ||
       pixels.size()!=std::uint64_t(width)*height)
        throw std::logic_error("Invalid compact movie pixels");
    if(width==view_width && height==view_height)return;
    std::vector<std::uint32_t> expanded(std::size_t(view_width)*view_height);
    for(unsigned y=0;y<height;++y) {
        auto *dst=expanded.data()+std::size_t(y)*view_width;
        const auto *src=pixels.data()+std::size_t(y)*width;
        std::copy_n(src,width,dst);
        std::fill(dst+width,dst+view_width,dst[width-1]);
    }
    const auto *last=expanded.data()+std::size_t(height-1)*view_width;
    for(unsigned y=height;y<view_height;++y)
        std::copy_n(last,view_width,expanded.data()+std::size_t(y)*view_width);
    pixels=std::move(expanded);
}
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
    const auto compact=native::submit_pixels.load(std::memory_order_acquire);
    const auto pitch=compact ? width : view_width;
    out.pixels.resize(std::size_t(pitch)*(compact ? height : view_height));
    // Each source column is a stack of 64-byte lines. Finish a short band
    // at a time so power-of-two destination rows do not evict one another.
    constexpr unsigned band_rows=8;
    for (unsigned top=0;top<height;top+=band_rows) {
        const auto rows=std::min(band_rows,height-top);
        for (unsigned column=0;column<width/16;++column) {
            const auto offset=(column*source_height+top)*64u;
            const auto *src=ram_access_range(decoded+offset,rows*64u);
            auto *dst=out.pixels.data()+std::size_t(top)*pitch+column*16;
            for (unsigned row=0;row<rows;++row)
                std::memcpy(dst+row*pitch,src+row*64,64);
        }
    }
    if (track)
        subtitles::apply(*track,movie->record,picture,rate,width,height,
                         std::span(out.pixels).first(std::size_t(pitch)*height),movie->card_outline,pitch);
    if(compact) {
        native::CompactPixels payload{{{image_descriptor,0,0},view_width,view_height,0,{}},
            width,height,std::move(out.pixels)};
        if(!payload.valid() ||
           !at1_tim2_transfer::accept(c,ld32(loop+16),payload.layout,
               std::size_t(view_width)*view_height*sizeof(std::uint32_t),
               [&](Cpu &cpu,unsigned owner,const auto &) {
                   return compact(cpu,owner,std::move(payload));
               },[&](at1_tim2_transfer::Publications &values){
                   values.remember(scene_source::ImageSource{image_descriptor,0,0},std::nullopt);
               }))
            throw std::runtime_error("Native compact movie publication failed");
        st64(image_descriptor+32,(tex0&~(15ull<<26))|(std::uint64_t(std::bit_width(view_width)-1)<<26));
        return;
    }
    for (unsigned y=0;y<height;++y) {
        auto *row=out.pixels.data()+std::size_t(y)*view_width;
        std::fill(row+width,row+view_width,row[width-1]);
    }
    const auto *last=out.pixels.data()+std::size_t(height-1)*view_width;
    for (unsigned y=height;y<view_height;++y)
        std::copy_n(last,view_width,out.pixels.data()+std::size_t(y)*view_width);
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

} // namespace ps2::renderer::at1_fmv

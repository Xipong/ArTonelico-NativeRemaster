#pragma once

#include "at1_display_source.hpp"
#include "at1_backdrop_layout.hpp"
#include "at1_camera_projection.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_native_capture.hpp"
#include <atomic>
#include <utility>
#include <vector>

namespace ps2::at1_backdrop_source {
using namespace ::at1::backdrop;

struct SurfaceImage {
    ::at1::display_resources::Lease resources;
    ::at1::display_resources::SurfaceId target;
    unsigned width{},height{};
    std::shared_ptr<const std::vector<std::uint32_t>> pixels;
    bool surround{};
    ::at1::display_resources::RasterLease raster{};
    ::at1::display_resources::RasterGrid grid{::at1::display_resources::RasterGrid::physical};
    std::shared_ptr<const ::at1::display_resources::BackdropSnapshot> pending{};
    bool valid() const noexcept {
        return resources && target && (target==resources->colors[0] || target==resources->colors[1]) &&
            width==resources->spec.width && height==resources->spec.height &&
            (pending ? !pixels && !raster : raster ? !pixels : pixels && pixels->size()==std::size_t(width)*height);
    }
};
using SurfaceSubmit=bool (*)(Cpu &,const SurfaceImage &);
inline std::atomic<SurfaceSubmit> surface_submit{};
using BandSubmit=bool (*)(const ::at1::display_resources::BandImage &);
inline std::atomic<BandSubmit> band_submit{};

// A changed bank or a write between capture spans still produces guest tiles,
// but those mixed versions cannot name a single raster for the menu fade.
struct BackdropCapture {
    ::at1::display_resources::Lease resources;
    ::at1::display_resources::RasterLease raster;
    std::shared_ptr<const ::at1::display_resources::CapturePixels> tiles;
    unsigned base{},next{};
    bool menu_density{};
    ram_revision::Proof contents{};
    std::array<std::array<ram_revision::Proof,height/band_height>,2> band_contents{};

    void append(const ::at1::display_resources::CaptureSpan &span,unsigned buffer,
                const ::at1::display_resources::CapturedTiles &capture,bool menu) {
        if(!span.first_tile)*this={span.resources,capture.raster,capture.storage,buffer,0,menu};
        if(!capture.raster || !tiles || resources!=span.resources || base!=buffer || raster!=capture.raster ||
           tiles!=capture.storage || next!=span.first_tile || capture.offset!=next*tile_bytes ||
           capture.length!=span.count*tile_bytes) {
            *this={};
            return;
        }
        menu_density=menu_density && menu;
        next+=span.count;
    }
};
inline BackdropCapture backdrop_capture,previous_capture;
// Producer-side provenance of the current bank. A subscribed revision is
// checked before each logical capture write and stamped after that write.
// Thus neither writes between spans nor later CPU/DMA edits can be hidden
// by restamping the completed frame. An ambiguous epoch/owner falls back
// to the existing byte observer, never to an unrelated raster.
struct PendingBackdrop {
    using Snapshot=::at1::display_resources::BackdropSnapshot;
    ::at1::display_resources::Lease resources;
    std::shared_ptr<Snapshot> snapshot;
    unsigned base{};
    std::uint64_t revision{};
    bool menu{};
    bool unchanged(const ::at1::display_resources::Lease &lease,unsigned buffer) const {
        return snapshot && lease && resources==lease && base==buffer && revision &&
            lease->epoch==scene_source::world_epoch.load(std::memory_order_acquire) &&
            ram_revision::stamp(base+current_offset,rgb_bytes,false)==revision;
    }
    void before(const ::at1::display_resources::CaptureSpan &span,unsigned buffer,bool density) {
        if(!span.first_tile) {
            *this={span.resources,std::make_shared<Snapshot>(),buffer,
                   ram_revision::stamp(buffer+current_offset,rgb_bytes,true),density};
        } else if(!unchanged(span.resources,buffer)) {
            *this={};
        } else menu=menu && density;
    }
    void after(const ::at1::display_resources::CaptureSpan &span,
               const std::shared_ptr<const ::at1::display_resources::CaptureReceipt> &receipt) {
        if(!snapshot)return;
        if(!snapshot->append(span.first_tile,span.count,receipt)) {*this={};return;}
        revision=ram_revision::stamp(base+current_offset,rgb_bytes,false);
    }
    std::shared_ptr<const Snapshot> image(const ::at1::display_resources::Lease &lease,unsigned buffer) const {
        return unchanged(lease,buffer) && snapshot->complete() ? snapshot : nullptr;
    }
};
inline PendingBackdrop pending_backdrop;
// Menu teardown retires author-side provenance, not already issued guest
// writes. A later overlapping CPU read still gets the original bytes, but a
// late materializer cannot resurrect the abandoned backdrop binding.
inline std::uint64_t capture_publication_epoch=1;
inline std::uint64_t capture_ram_frontier{};


// 1348D0 copies current into old before starting another capture. Artwork
// packing can also replace current. Either bank may then be edited by the EE.
// The deferred RAM materializer invokes this inner transition in source
// order. Ordinary callers must first observe the older pending writes.
inline void finish_current_capture() {
    if(backdrop_capture.raster && backdrop_capture.next==tile_count)
        previous_capture=std::move(backdrop_capture);
    backdrop_capture={};
}
inline void end_current_capture() {
    pending_backdrop={};
    // Freeze provenance only through the last capture that can update it.
    // Packing still observes its actual RGBA source, not a later unrelated
    // GPU write or pending captures from a retired menu.
    ram_observe_through(capture_ram_frontier);
    capture_ram_frontier=0;
    finish_current_capture();
}
inline ::at1::display_resources::RasterLease captured_band(const ::at1::display_resources::Lease &resources,
        unsigned base,unsigned band,bool old,std::shared_ptr<const ::at1::display_resources::CapturePixels> *tiles=nullptr) {
    constexpr auto extent=width*band_height*3;
    const auto offset=old ? old_offset : current_offset;
    if(band>=height/band_height || base>kRamSize-offset-rgb_bytes)return {};
    const auto address=base+offset+band*extent;
    // The old bank may be read while a capture into the current bank is
    // pending. Observe this band only; lack of a known raster falls back to
    // the same guest-grid bytes instead of joining another bank's writer.
    ram_observe(address,extent);
    for(auto *capture:{&backdrop_capture,&previous_capture}) {
        if(!resources || capture->resources!=resources || capture->base!=base || capture->next!=tile_count)continue;
        if(capture->band_contents[unsigned(old)][band].check(address,extent,[&] {
            const auto bytes=capture->tiles->read();
            return bytes.size()==rgb_bytes && !std::memcmp(bytes.data()+band*extent,ram_access_range(address,extent),extent);
        })) {
            if(tiles)*tiles=capture->tiles;
            return capture->raster;
        }
    }
    return {};
}
struct PreparedBand {
    ::at1::display_resources::RasterBand source;
    unsigned stack{},record{};
};
inline PreparedBand prepared_band;

inline ::at1::display_resources::RasterLease captured_backdrop(
    const ::at1::display_resources::Lease &resources,unsigned base) {
    if(base>kRamSize-current_offset-rgb_bytes)return {};
    const auto address=base+current_offset;
    ram_observe(address,rgb_bytes);
    auto &capture=backdrop_capture;
    if(!resources || capture.resources!=resources || capture.base!=base || capture.next!=tile_count)return {};
    // A menu may update the guest RGB after a scheduler boundary or after
    // capture completes. Admit the native raster only for those exact bytes.
    const bool match=capture.contents.check(address,rgb_bytes,[&] {
        const auto captured=capture.tiles->read();
        return captured.size()==rgb_bytes && !std::memcmp(captured.data(),ram_access_range(address,rgb_bytes),rgb_bytes);
    });
    return match ? capture.raster : nullptr;
}

inline void require_source() {
    constexpr auto proof=source_memory_revision::Proof::backdrop_source;
    struct Span {unsigned first,bytes,hash;};
    static constexpr Span spans[]{
        {0x109f70,0xf4,0x89eeeb51},
        {0x133b5c,0x4e4,0x1a1d13e7}, {0x13427c,0x104,0x7693cc7b},
        {0x134590,0x340,0x6cfad859}, {0x134c34,0xfc,0xade2e3f3},
        {0x13520c,0x268,0x947f08b1},
        {0x2beeec,8,0xfbef18da}, {0x2befd0,8,0xbc3e65fa},
        {0x2cda64,8,0xfbef18da}, {0x2cdd2c,8,0xbc3e65fa},
        {0x2d34e8,8,0xbc3e65fa}, {0x2d3708,8,0xaaac9c20},
        {0x30bfc4,8,0xfbef18da}, {0x30c73c,8,0x3b9fcbba},
        {0x2c2800,8,0x3cdd003a}, {0x2c6528,8,0xbc3e65fa},
        {0x2c8300,8,0x6d2a9c89}, {0x30db34,8,0x7c8db31a},
        {0x2d4184,8,0xbc3e65fa}, {0x2d4944,8,0x2b4857dc},
        {0x2d6658,8,0xbc3e65fa}, {0x2d69b8,8,0xbc3e65fa},
        {0x2d6d80,8,0xbc3e65fa},
    };
    static_assert([] {
        for (const auto s:spans) {
            if(!source_memory_revision::covers_code(proof,s.first,s.bytes))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
        for(const auto s:spans) {
            unsigned hash=ram_source_hash(s.first,s.bytes);
            if(hash!=s.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native backdrop source changed");
}
// Return slots relative to 1345E8's frame. The parent at 134C34 has
// saved the screen-specific return, and 134CA0 connects the two frames.
inline bool surrounds_ui(unsigned sp) {
    if((sp&15u) || sp>kRamSize-104 || ld64(sp+72)!=0x134ca0) return false;
    switch(ld64(sp+96)) {
    case 0x2beef4: case 0x2befd8: // In-game main menu
    case 0x2cda6c: case 0x2cdd34: // System
    case 0x2d34f0: case 0x2d3710: // Title
    case 0x30bfcc: case 0x30c744: // Save/Load
    case 0x2c2808: case 0x2c6530: // Status and Cards
    case 0x2c8308: case 0x30db3c: // Formation and Equipment
    case 0x2d418c: case 0x2d494c: // Extra and Reyvateil
    case 0x2d6660: case 0x2d69c0: // Grathnode and Music Hall
    case 0x2d6d88: // Movie Theater selection menu
        return true;
    default:
        return false;
    }
}

inline bool surround_band(unsigned sp) {
    return ::at1::camera::active_x_scale()<1.f && surrounds_ui(sp);
}

// 111844's exact 48-byte frame belongs to the three backdrop band draws.
// Extend the destination by the same number of texels inserted in its view.
inline void surround_band_sprite(const Cpu &c,unsigned index,std::uint32_t &x0,
                                 std::uint32_t &x1,std::uint32_t &u1) {
    const auto sp=c.r[29].w[0];
    if(index!=1 || (sp&15u) || sp>kRamSize-152) return;
    const auto caller=ld64(sp+32);
    if(caller!=0x134724 && caller!=0x134788 && caller!=0x134888) return;
    const auto view_width=1u<<unsigned((ld64(descriptor+32)>>26)&15u);
    if(view_width!=band_view_width || !surround_band(sp+48)) return;
    constexpr auto padding=band_padding*16;
    if(x0<padding || x1>65535-padding || u1>16383-2*padding)
        throw std::runtime_error("Native backdrop surround exceeds the band chart");
    x0-=padding;
    x1+=padding;
    u1+=2*padding;
}

inline ::at1::display_resources::RasterBand take_band(const Cpu &c,unsigned index,unsigned record) {
    const auto sp=c.r[29].w[0];
    if(!prepared_band.source || index!=1 || (sp&15u) || sp>kRamSize-152 ||
       sp+48!=prepared_band.stack || record!=prepared_band.record) return {};
    const auto caller=ld64(sp+32);
    if(caller!=0x134724 && caller!=0x134788 && caller!=0x134888) return {};
    return std::exchange(prepared_band,{}).source;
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

// Decode directly to the shader's immutable word layout. The guest keeps its
// tiled RGB bank and may write any part of it between publications. Store and
// DMA page revisions also cover aliases and timeline replacement.
struct SurfacePixels {
    ram_revision::Proof proof;
    std::shared_ptr<const std::vector<std::uint32_t>> words;
    auto read(unsigned address) {
        auto decode=[&] {
            auto next=std::make_shared<std::vector<std::uint32_t>>(width*height);
            decode_surface(ram_access_range(address,rgb_bytes),next->data());
            words=std::move(next);
            return true;
        };
        // All publishers execute on the EE owner. If a concurrent store
        // invalidated the proof, this publication still owns its decoded
        // words and the following read revalidates the source.
        proof.check(address,rgb_bytes,decode);
        return words;
    }
};
inline SurfacePixels surface_pixels;

// Queued draws retain their own immutable operands. A checkpoint replacement
// can restore the same stack and source addresses with different pixels.
inline void retire_capture() {
    ++capture_publication_epoch;
    capture_ram_frontier=0;
    backdrop_capture={};previous_capture={};pending_backdrop={};
    prepared_band={};
    surface_pixels={};
}

inline void release(Cpu &c) {
    require_source();
    const auto consume=at1_tim2_transfer::retire.load(std::memory_order_acquire);
    if(!consume)throw std::runtime_error("Native backdrop retirement is not installed");
    retire_capture();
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
    end_current_capture();prepared_band={};
    auto *bytes=ram_access_range(address,count*4);
    note_ram_write(address,count*3);
    for(unsigned i=0;i<count;++i) {
        const auto *from=bytes+i*4;
        auto *to=bytes+i*3;
        const auto r=from[0],g=from[1],b=from[2];
        to[0]=r;to[1]=g;to[2]=b;
    }
    // Charge the original 13427C pixel packer; removed transport has no work.
    c.budget-=(width*height/(tile*tile))*(64*29+5);c.pc=c.r[31].w[0];
}
// Each bank has fourteen independent source bands. Publishing the next
// descriptor must preserve its ordering, even when the EE has not changed
// any of the bytes or the sampling chart used by the linear projection.
struct BandPixels {
    ram_revision::Proof proof;
    unsigned stride{},side{};
    std::vector<std::uint8_t> bytes;
    std::span<const std::uint8_t> read(unsigned address,unsigned view_width,unsigned padding) {
        if (stride!=view_width || side!=padding) {
            proof={};
            stride=view_width;side=padding;
        }
        proof.check(address,width*band_height*3,[&] {
            bytes=linear_image(ram_access_range(address,width*band_height*3),band_height,stride,side);
            return true;
        });
        return bytes;
    }
};
inline std::array<std::array<BandPixels,height/band_height>,2> band_pixels;

// Replaces only the shared author's IMAGE call. The original sprite writer
// retains the authored tint, alpha, shift, clipping and ordered blend state.
// The material at descriptor 1 names this immutable revision; no address
// lookup connects the source image to the following draw.
inline void publish_band(Cpu &c,unsigned band,bool old,bool immediate_draw=false) {
    require_source();
    if(band>=height/band_height || c.r[18].w[0]!=display)
        throw std::runtime_error("Native backdrop band operands changed");
    const auto address=pixels((old?old_offset:current_offset)+band*width*band_height*3,
                              width*band_height*3);
    const auto tex0=ld64(descriptor+32);
    const auto view_width=texture_width(tex0);
    if(!view_width)
        throw std::runtime_error("Native backdrop material extent changed");
    const auto sp=c.r[29].w[0];
    const auto side=view_width==band_view_width && surround_band(sp)?band_padding:0;
    prepared_band={};
    using ::at1::display_resources::RasterGrid;
    const auto base=address-(old?old_offset:current_offset)-band*width*band_height*3;
    const auto resources=at1_display_source::owner.current();
    constexpr unsigned records=0xc3ee40;
    const auto record=records+band*96;
    const bool adjacent=immediate_draw && ld32(record+80)==1u;
    if(!old) {
        if(auto pending=pending_backdrop.image(resources,base)) {
            const bool physical=adjacent && pending_backdrop.menu && view_width==band_view_width && surrounds_ui(sp);
            ::at1::display_resources::RasterBand source{nullptr,band*band_height,side,
                physical ? RasterGrid::physical : RasterGrid::guest,nullptr,std::move(pending)};
            if(adjacent)prepared_band={std::move(source),sp,record};
            else {
                const auto submit=band_submit.load(std::memory_order_acquire);
                if(!submit || !submit({std::move(source),view_width}))
                    throw std::runtime_error("Native backdrop pending IMAGE publication failed");
            }
            at1_tim2_transfer::publications().objects[descriptor].image=true;
            c.r[2].d[0]=0;
            return;
        }
    }
    auto raster=adjacent && !old && view_width==band_view_width && surrounds_ui(sp) ?
        captured_backdrop(resources,base) : nullptr;
    if(!backdrop_capture.menu_density)raster.reset();
    const auto grid=raster ? RasterGrid::physical : RasterGrid::guest;
    auto tiles=backdrop_capture.tiles;
    if(!raster)raster=captured_band(resources,base,band,old,&tiles);
    if(raster) {
        ::at1::display_resources::RasterBand source{raster,band*band_height,side,grid,std::move(tiles)};
        if(adjacent)prepared_band={std::move(source),sp,record};
        else {
            const auto submit=band_submit.load(std::memory_order_acquire);
            if(!submit || !submit({std::move(source),view_width}))
                throw std::runtime_error("Native backdrop captured IMAGE publication failed");
        }
        at1_tim2_transfer::publications().objects[descriptor].image=true;
        c.r[2].d[0]=0;
        return;
    }
    const auto image=band_pixels[unsigned(old)][band].read(address,view_width,side);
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
    const auto sp=c.r[29].w[0];
    const bool ui_stack=sp<=kRamSize-120 && !(sp&15u) && ld64(sp+8)==0x134804;
    const bool surround=ui_stack && surrounds_ui(sp+16);
    const auto caller=ui_stack ? ld64(sp+112) : 0;
    const auto address=pixels(current_offset,width*height*3);
    const bool menu_fade=caller==0x2befd8 || caller==0x2cdd34;
    using ::at1::display_resources::RasterGrid;
    if(auto pending=pending_backdrop.image(resources,address-current_offset)) {
        const auto grid=menu_fade && pending_backdrop.menu ? RasterGrid::physical : RasterGrid::guest;
        const SurfaceImage value{resources,resources->colors[bank],width,height,nullptr,surround,nullptr,grid,
                                 std::move(pending)};
        const auto submit=surface_submit.load(std::memory_order_acquire);
        if(!value.valid() || !submit || !submit(c,value))
            throw std::runtime_error("Native backdrop pending surface publication failed");
        c.r[2].d[0]=0;
        return;
    }
    const auto raster=captured_backdrop(resources,address-current_offset);
    const auto grid=menu_fade && backdrop_capture.menu_density ? RasterGrid::physical : RasterGrid::guest;
    const auto image=raster ? nullptr : surface_pixels.read(address);
    const SurfaceImage value{resources,resources->colors[bank],width,height,image,surround,raster,grid};
    const auto submit=surface_submit.load(std::memory_order_acquire);
    if(!value.valid() || !submit || !submit(c,value))
        throw std::runtime_error("Native backdrop surface publication failed");
    c.r[2].d[0]=0;
}
}

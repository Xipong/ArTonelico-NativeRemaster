#pragma once

#include "ps2/generated.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_geometry.hpp"
#include "at1_texture_manager.hpp"
#include <stdexcept>
#include "../../engine/include/at1/effect_modes.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>

namespace ps2::at1_effect_graph_cut {
// Source-bound authored-effect writer retirement. This is not a renderer admission
// or a GIF filter. The caller owns the entire graph and the native stage.
// Across a yield only an authenticated guest stack may recover ownership.
enum class Author { wave, mode5, plain, layered };
inline constexpr std::uint64_t observed_flags=0x6464445444460f80ULL;
inline constexpr std::uint64_t wave_tag=0x60ab400000008001ULL, wave_regs=0xffffffffff535361ULL;
inline constexpr std::uint64_t hse_sprite_regs=0xffffffffff434316ULL, hse_quad_regs=0xffffff4343434316ULL;
inline constexpr std::uint64_t projected_hse_sprite_regs=0xffffffffff535316ULL;
inline constexpr std::uint64_t projected_hse_quad_regs=0xffffff5353535316ULL;
namespace detail {
enum class Route { none, horizontal, vertical, mode5, plain, layered };
[[nodiscard]] constexpr Author source_author(Route route) noexcept {
    switch (route) {
    case Route::mode5: return Author::mode5;
    case Route::plain: return Author::plain;
    case Route::layered: return Author::layered;
    default: return Author::wave;
    }
}
[[nodiscard]] inline Route eligible_route(const Cpu &c, Author author) noexcept {
    // Direct calls pass actor in a0; the dispatcher retains the effect in s0.
    // The compound authors pass the effect in both registers.
    const auto effect=c.r[16].w[0];
    if (!effect || (effect&7) || effect>kRamSize-264 ||
        c.r[16].d[0]!=effect || (author!=Author::plain && c.r[4].d[0]!=effect)) return Route::none;
    const auto mode=ld32(effect+20);
    const auto flags=ld64(effect+256);
    Route route=Route::none;
    if (author==Author::mode5) {
        // The 0x17f1a0 composite has no axis argument. Sharing the vertical
        // strip writer does not give it the shared wave's continuation ABI.
        if (mode==5 && (flags&0x100)!=0) route=Route::mode5;
    } else if (author==Author::plain) {
        const auto actor=ld32(effect+8);
        const auto return_pc=mode==0 ? 0x17f190u : 0x17f214u;
        if (::at1::effect_recipe::plain_mode(mode) && (flags&0x400) && actor &&
            actor<=kRamSize-160 && c.r[4].d[0]==actor && c.r[5].d[0]==1 &&
            !c.r[6].d[0] && !c.r[8].d[0] && !c.r[9].d[0] &&
            c.r[7].w[0]==ld32(effect+36) && c.r[31].d[0]==return_pc)
            route=Route::plain;
    } else if (author==Author::layered) {
        if (::at1::effect_recipe::layered_mode(mode,ld32(effect+24)) && c.r[31].d[0]==0x17f234)
            route=Route::layered;
    } else if (flags==observed_flags) {
        const auto wave=::at1::effect_recipe::wave_route(mode,ld32(effect+24));
        if (wave!=::at1::effect_recipe::WaveRoute::none) {
            const bool vertical=wave==::at1::effect_recipe::WaveRoute::vertical;
            if (c.r[5].d[0]==(vertical ? 0u : 1u)) route=vertical ? Route::vertical : Route::horizontal;
        }
    }
    if ((route==Route::plain || route==Route::layered) &&
        (ld64(0xa76e28)!=wave_tag || ld64(0xa76e30)!=0xa0aa400000008001ULL ||
         ld64(0xa76e38)!=projected_hse_quad_regs)) return Route::none;
    return route!=Route::none && ld64(0x992a50)==wave_tag && ld64(0x992a58)==wave_regs &&
        ld64(0xa76df0)==0x60bb400000008001ULL && ld64(0xa76df8)==0xa0ba400000008001ULL &&
        ld64(0xa76e00)==hse_quad_regs ? route : Route::none;
}
inline thread_local Route armed=Route::none;
[[nodiscard]] inline bool synchronous() noexcept { return armed!=Route::none; }
struct WriterCounts { unsigned clears{}, hse_tags{}, surface_instances{}; };
inline thread_local WriterCounts writers{};
struct Continuation {
    const Cpu *cpu{};
    std::uint32_t root_sp{}, owner{};
    std::uint64_t caller{}, layout{};
    int guest{-1};
    std::uint32_t next_pc{}, next_sp{};
    std::uint64_t next_ra{};
    std::uint64_t frame{};
    WriterCounts proof{};
    unsigned resumes{};
    Route route{};
    std::uint32_t return_pc{};
};
inline thread_local Continuation continuation{};
inline thread_local int admitted_guest=-1;
inline thread_local std::uint64_t admitted_frame=0;
inline thread_local bool resume_dispatch=false;
inline void record(unsigned WriterCounts::*counter) noexcept {
    ++(writers.*counter);
    if (continuation.frame) ++(continuation.proof.*counter);
}
[[nodiscard]] inline std::uint64_t saved_at(std::uint32_t sp, unsigned offset) noexcept {
    if (!sp || (sp&7) || sp>kRamSize-offset-8) return 0;
    return ld64(sp+offset);
}
[[nodiscard]] inline std::uint64_t saved(const Cpu &c, unsigned offset) noexcept { return saved_at(c.r[29].w[0],offset); }
[[nodiscard]] inline bool resuming(const Cpu &c, unsigned child_bytes, bool middle) noexcept {
    const auto &p=continuation;
    const auto sp=c.r[29].w[0];
    const auto owner_bytes=p.route==Route::plain ? 0u : p.route==Route::layered ? 1376u :
        p.route==Route::mode5 ? 3248u : 1456u;
    if ((!synchronous() && !resume_dispatch) || p.cpu!=&c || !sp || (sp&15) || std::uint64_t(sp)+child_bytes+128+owner_bytes!=p.root_sp ||
        p.layout!=gs::authored_scene::layout.load(std::memory_order_acquire)) return false;
    const auto wrap=sp+child_bytes, owner=wrap+128;
    const auto continuation_pc=saved_at(wrap,104);
    if (p.route==Route::plain) return middle && continuation_pc==p.return_pc &&
        (p.return_pc==0x17f190 || p.return_pc==0x17f214) &&
        saved_at(wrap,32)==p.owner && saved_at(p.root_sp,8)==p.caller;
    if (p.route==Route::layered) return
        (middle ? continuation_pc==0x17e41c : (continuation_pc==0x17e2d4 || continuation_pc==0x17e5dc)) &&
        saved_at(owner,1360)==0x17f234 && saved_at(owner,1344)==p.owner &&
        saved_at(p.root_sp,8)==p.caller;
    // 0x17ea7c saves the dispatcher's owner in r16 before changing r16 to
    // owner+44 and r17 to owner. The saved r17 is an unrelated caller value.
    if (p.route==Route::mode5) return !middle && (continuation_pc==0x17ec84 || continuation_pc==0x17f030) &&
        saved_at(owner,3240)==0x17f1a8 && saved_at(owner,3200)==p.owner && saved_at(p.root_sp,8)==p.caller;
    return (middle ? continuation_pc==0x17e8b4 : (continuation_pc==0x17e7ac || continuation_pc==0x17ea60)) &&
        saved_at(owner,1440)==0x17f24c && saved_at(owner,1408)==p.owner && saved_at(p.root_sp,8)==p.caller;
}

}

[[nodiscard]] inline bool pending() noexcept { return detail::continuation.cpu!=nullptr; }
inline void cancel() noexcept {
    detail::continuation={}; detail::resume_dispatch=false; detail::admitted_guest=-1; detail::admitted_frame=0;
}
inline void stage_guest(int guest,std::uint64_t frame=0) noexcept {
    detail::admitted_guest=guest;
    detail::admitted_frame=tail_trace::includes(frame) ? frame : 0;
}
inline void before_dispatch(const Cpu &c,int guest,bool handler) noexcept {
    auto &p=detail::continuation;
    detail::resume_dispatch=!handler && p.cpu==&c && p.guest==guest && p.next_pc &&
        p.next_pc==c.pc && p.next_sp==c.r[29].w[0] && p.next_ra==c.r[31].d[0];
    if (detail::resume_dispatch && p.frame) ++p.resumes;
}
inline void after_dispatch(const Cpu &c,int guest,bool handler) noexcept {
    auto &p=detail::continuation;
    if (!handler && p.cpu==&c && p.guest==guest && (detail::resume_dispatch || !p.next_pc)) {
        p.next_pc=c.pc & ~kUnwind;
        p.next_sp=c.r[29].w[0];
        p.next_ra=c.r[31].d[0];
    }
    detail::resume_dispatch=false;
}

// The generated dispatcher owns the real completion boundary, including
// resumed calls. It may never replace a live receipt with a nested one.
[[nodiscard]] inline bool can_begin(const Cpu &c, Author author=Author::wave) noexcept {
    auto &p=detail::continuation;
    if (p.cpu && p.layout!=gs::authored_scene::layout.load(std::memory_order_acquire)) p={};
    const auto caller=detail::saved(c,8);
    return !p.cpu && (caller==0x1db8e8 || caller==0x130448) && detail::eligible_route(c,author)!=detail::Route::none;
}
inline void finish(const Cpu &c, Author author=Author::wave) noexcept {
    auto &p=detail::continuation;
    if ((detail::synchronous() || detail::resume_dispatch) && p.cpu==&c && detail::source_author(p.route)==author && c.r[29].w[0]==p.root_sp &&
        c.r[16].d[0]==p.owner && detail::saved(c,8)==p.caller) {
        if (p.frame) std::fprintf(stderr,"[authored-writer-complete] frame=%llu clear=%u hse=%u wave=%u resumes=%u\n",
            static_cast<unsigned long long>(p.frame),p.proof.clears,p.proof.hse_tags,p.proof.surface_instances,p.resumes);
        p={};
        detail::resume_dispatch=false;
    }
}
class Scoped {
    detail::Route prior_;
    detail::WriterCounts prior_writers_;
public:
    // Only around a pinned original author call, after render admission.
    Scoped(const Cpu &c, bool staged, bool retain_across_yield=false, Author author=Author::wave) noexcept
        : prior_(detail::armed), prior_writers_(detail::writers) {
        detail::armed=staged && prior_==detail::Route::none ? detail::eligible_route(c,author) : detail::Route::none;
        detail::writers={};
        if (detail::synchronous() && retain_across_yield && can_begin(c,author)) {
            detail::continuation={&c,c.r[29].w[0],c.r[16].w[0],detail::saved(c,8),
                gs::authored_scene::layout.load(std::memory_order_acquire),std::exchange(detail::admitted_guest,-1)};
            detail::continuation.frame=std::exchange(detail::admitted_frame,0);
            detail::continuation.route=detail::armed;
            detail::continuation.return_pc=c.r[31].w[0];
        }
    }
    ~Scoped() { detail::armed=prior_; detail::writers=prior_writers_; }
    [[nodiscard]] detail::WriterCounts counts() const noexcept { return detail::writers; }
    Scoped(const Scoped &)=delete;
    Scoped &operator=(const Scoped &)=delete;
};

// The effect clear's first tag configures the original scratch allocation.
// Retain that material setup and its real flush, then let the native surface
// attachment perform the clear. No geometry tag or XYZ assembler state is made.
inline constexpr std::uint64_t clear_phase=0x53434c5200000000ull;
[[nodiscard]] inline bool clear_active(const Cpu &c) noexcept {
    const auto sp=c.r[29].w[0];
    return sp && !(sp&15) && sp<=kRamSize-96 &&
        ld64(sp+48)==(clear_phase|c.r[17].w[0]);
}
[[nodiscard]] inline bool clear_owned(const Cpu &c) noexcept {
    const auto caller=detail::saved(c,88);
    return (caller==0x17ad00 || caller==0x179b38) && detail::resuming(c,96,caller==0x179b38);
}
[[nodiscard]] inline bool clear_finish(Cpu &c,unsigned depth) {
    const auto retire=at1_geometry::world_material.load(std::memory_order_acquire);
    const auto sp=c.r[29].w[0],writer=c.r[17].w[0];
    if(!clear_active(c)) {
        if(!retire || !clear_owned(c))return false;
        const auto start=c.r[16].w[0];
        if(!writer || writer>kRamSize-52 || !start)throw std::runtime_error("Resident clear source allocation is invalid");
        st64(start+16,(ld64(start+16)&~std::uint64_t{511})|((c.r[18].d[0]>>5)&511));
        st32(writer,ld32(writer)+128); // first source tag only
        st64(sp+48,clear_phase|writer);
        set32(c.r[4],writer);set32(c.r[31],0x17b2c8);c.pc=0x10694c;
        if(depth<kMaxDepth)dispatch(c,0,depth+1);
        if(c.pc!=0x17b2c8)return true;
    }
    scene_source::MaterialTail tail;
    tail.mask=scene_source::material_prim|scene_source::material_rgbaq|scene_source::material_test;
    tail.prim=6;tail.rgbaq=std::uint64_t{0x3f800000}<<32;tail.test=0x30000;
    if(!retire || !retire(c,writer,tail))throw std::runtime_error("Resident clear material retirement failed");
    st64(sp+48,0);
    c.r[16].d[0]=ld64(sp+64);c.r[17].d[0]=ld64(sp+72);c.r[18].d[0]=ld64(sp+80);c.r[31].d[0]=ld64(sp+88);
    set32(c.r[29],sp+96);c.pc=c.r[31].w[0];detail::record(&detail::WriterCounts::clears);
    return true;
}

// The admitted HSE leaf retains only resource callbacks and material state.
// The unused source-frame word survives a save/load or yielding upload; a
// resumed leaf must never enter the removed writer with absent corner scratch.
inline constexpr std::uint32_t hse_phase=0x48534532u;
inline void hse_entry(const Cpu &c) {
    const auto sp=c.r[29].w[0];
    if(at1_geometry::world_material.load(std::memory_order_acquire) && sp>=144 && sp<=kRamSize)
        st32(sp-144+44,0);
}
[[nodiscard]] inline bool hse_owned(const Cpu &c) noexcept {
    const auto caller=detail::saved(c,120);
    if(caller!=0x17ad90 && caller!=0x179bc4 && caller!=0x17b00c && caller!=0x179a90)return false;
    return detail::resuming(c,144,caller==0x179a90 || caller==0x179bc4);
}
[[nodiscard]] inline bool hse_active(const Cpu &c) noexcept {
    const auto sp=c.r[29].w[0],actor=c.r[18].w[0];
    return sp && !(sp&15) && sp<=kRamSize-144 && actor && actor<=kRamSize-160 &&
        ld32(sp+44)==(hse_phase^actor);
}
[[nodiscard]] inline bool hse_prepare(Cpu &c) {
    if(!hse_owned(c) || !at1_geometry::world_material.load(std::memory_order_acquire))return false;
    const auto actor=c.r[18].w[0],part=c.r[19].w[0],sp=c.r[29].w[0];
    if(!actor || actor>kRamSize-160 || !part || part>kRamSize-28 || !sp || sp>kRamSize-144)
        throw std::runtime_error("Resident HSE source allocation is invalid");
    const auto image=static_cast<std::int16_t>(ld16(actor+52+((ld32(part+20)>>13)&62)));
    if(image<0)throw std::runtime_error("Resident HSE source image changed after publication");
    set32(c.r[12],static_cast<unsigned>(image));set32(c.r[22],static_cast<unsigned>(image));
    st32(sp+44,hse_phase^actor);
    return true;
}
inline void hse_complete(Cpu &c) {
    if(!hse_active(c))throw std::runtime_error("Resident HSE continuation lost its source phase");
    const auto actor=c.r[18].w[0],part=c.r[19].w[0];
    const auto image=static_cast<unsigned>(static_cast<std::int16_t>(ld16(actor+52+((ld32(part+20)>>13)&62))));
    const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t{320}*image;
    if(image>32767 || descriptor>kRamSize-320u)
        throw std::runtime_error("Resident HSE material descriptor is invalid");
    const auto flags=ld32(part+20),square=ld32(part+8)>>28;
    const auto width=square ? square*8 : ld16(part+12),height=square ? square*8 : ld16(part+14);
    const auto angle=(int(ld16(part+16))+static_cast<std::int16_t>(ld16(actor+132)))%4096;
    const bool rotated=angle!=0 && angle!=4095;
    const auto actor_flags=ld32(actor+148);
    const bool flip_x=bool(flags&1)!=(!rotated && bool(actor_flags&2));
    const bool flip_y=bool(flags&2)!=(!rotated && bool(actor_flags&4));
    const auto endpoint=[](unsigned first,unsigned extent,bool flip) {
        return flip ? (first ? first*16-1 : 0) : ((first+extent)*16+unsigned(first+extent<256));
    };
    const auto u=endpoint(ld16(part),width,flip_x),v=endpoint(ld16(part+2),height,flip_y);
    scene_source::MaterialTail tail;
    tail.mask=scene_source::material_prim|scene_source::material_tex0|scene_source::material_rgbaq|scene_source::material_uv;
    tail.prim=static_cast<unsigned>((ld64(rotated ? 0xa76df8 : 0xa76df0)>>47)&0x7ffu);
    tail.tex0=ld64(static_cast<unsigned>(descriptor+32));
    tail.image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    tail.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),tail.tex0);
    const auto alpha=(unsigned(ld8(actor+119))*(128-((flags&1023)>>3)))/128;
    tail.rgbaq=(ld32(actor+116)&0xffffffu)|(alpha<<24)|(std::uint64_t{0x3f800000}<<32);
    tail.uv=(u&0x3fffu)|(std::uint64_t(v&0x3fffu)<<16);
    const auto retire=at1_geometry::world_material.load(std::memory_order_acquire);
    if(!retire || !retire(c,c.r[16].w[0],tail))throw std::runtime_error("Resident HSE material retirement failed");
    st32(c.r[29].w[0]+44,0);
    detail::record(&detail::WriterCounts::hse_tags);
}
[[nodiscard]] inline bool hse_flush(Cpu &c,unsigned depth) {
    if(!hse_active(c))throw std::runtime_error("Resident HSE flush lost its source phase");
    const auto writer=c.r[16].w[0];
    if(ld32(writer)!=ld32(writer+4)) {
        c.r[4].d[0]=c.r[16].d[0];set32(c.r[31],0x126784u);c.pc=0x10694cu;
        if(depth<kMaxDepth)dispatch(c,0,depth+1);
        if(c.pc!=0x126784u)return false;
    }
    hse_complete(c);return true;
}

// Direct HSE shares the same persistent unit mesh, with a raw world camera.
// Preserve its original resource calls and cumulative context side effects;
// local corner projection and all three packet writers are retired together.
inline constexpr std::uint64_t projected_hse_phase=0x4853505200000000ull;
inline void projected_hse_entry(const Cpu &c) {
    const auto sp=c.r[29].w[0];
    if(at1_geometry::world_material.load(std::memory_order_acquire) && sp>=352 && sp<=kRamSize)
        st64(sp-352+216,0);
}
[[nodiscard]] inline bool projected_hse_owned(const Cpu &c) noexcept {
    const auto route=detail::synchronous() ? detail::armed : detail::continuation.route;
    if((route!=detail::Route::plain && route!=detail::Route::layered) || detail::saved(c,296)!=0x127a58)return false;
    const auto caller=detail::saved(c,352+72);
    const bool middle=caller==0x179a80;
    return (middle || (route==detail::Route::layered && caller==0x17aff8)) && detail::resuming(c,352+80,middle);
}
[[nodiscard]] inline bool projected_hse_active(const Cpu &c) noexcept {
    const auto sp=c.r[29].w[0],actor=c.r[20].w[0];
    return sp && !(sp&15) && sp<=kRamSize-352 && actor && actor<=kRamSize-160 &&
        ld64(sp+216)==(projected_hse_phase|actor);
}
[[nodiscard]] inline bool projected_hse_prepare(Cpu &c) {
    if(!projected_hse_owned(c) || !at1_geometry::world_material.load(std::memory_order_acquire))return false;
    const auto actor=c.r[20].w[0],part=c.r[19].w[0],sp=c.r[29].w[0];
    if(!actor || actor>kRamSize-160 || !part || part>kRamSize-28 || !sp || sp>kRamSize-352)
        throw std::runtime_error("Resident projected HSE source allocation is invalid");
    const auto image=static_cast<std::int16_t>(ld16(actor+52+((ld32(part+20)>>13)&62)));
    if(image<0)throw std::runtime_error("Resident projected HSE source image changed after publication");
    set32(c.r[21],static_cast<unsigned>(image));set32(c.r[2],0);
    st64(sp+216,projected_hse_phase|actor);
    return true;
}
inline void projected_hse_complete(Cpu &c) {
    if(!projected_hse_active(c))throw std::runtime_error("Resident projected HSE continuation lost its source phase");
    const auto actor=c.r[20].w[0],part=c.r[19].w[0],context=c.r[30].w[0];
    const auto image=static_cast<unsigned>(static_cast<std::int16_t>(ld16(actor+52+((ld32(part+20)>>13)&62))));
    const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t{320}*image;
    if(image>32767 || descriptor>kRamSize-320u || context>kRamSize-1160)
        throw std::runtime_error("Resident projected HSE material descriptor is invalid");
    const auto flags=ld32(part+20),square=ld32(part+8)>>28;
    const auto width=square ? square*8 : ld16(part+12),height=square ? square*8 : ld16(part+14);
    const auto angle=(int(ld16(part+16))+static_cast<std::int16_t>(ld16(actor+132)))%4096;
    const bool rotated=angle!=0 && angle!=4095;
    const auto actor_flags=ld32(actor+148);
    const bool flip_x=bool(flags&1)!=(!rotated && bool(actor_flags&2));
    const bool flip_y=bool(flags&2)!=(!rotated && bool(actor_flags&4));
    const auto u=(ld16(part)+(flip_x ? 256 : width))*16u;
    const auto v=(ld16(part+2)+(flip_y ? 256 : height))*16u;
    scene_source::MaterialTail tail;
    tail.mask=scene_source::material_prim|scene_source::material_tex0|scene_source::material_rgbaq|scene_source::material_uv;
    tail.prim=static_cast<unsigned>((ld64(!rotated && ld32(context+1156) ? 0xa76e28 : 0xa76e30)>>47)&0x7ffu);
    tail.tex0=ld64(static_cast<unsigned>(descriptor+32));
    tail.image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    tail.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),tail.tex0);
    const auto alpha=(unsigned(ld8(actor+119))*(128-((flags&1023)>>3)))/128;
    tail.rgbaq=(ld32(actor+116)&0xffffffu)|(alpha<<24)|(std::uint64_t{0x3f800000}<<32);
    tail.uv=(u&0x3fffu)|(std::uint64_t(v&0x3fffu)<<16);
    const auto retire=at1_geometry::world_material.load(std::memory_order_acquire);
    if(!retire || !retire(c,c.r[16].w[0],tail))throw std::runtime_error("Resident projected HSE material retirement failed");
    st64(c.r[29].w[0]+216,0);
    set32(c.r[14],ld32(c.r[29].w[0]+208));
    detail::record(&detail::WriterCounts::hse_tags);
}
[[nodiscard]] inline bool projected_hse_flush(Cpu &c,unsigned depth) {
    if(!projected_hse_active(c))throw std::runtime_error("Resident projected HSE flush lost its source phase");
    const auto writer=c.r[16].w[0];
    if(ld32(writer)!=ld32(writer+4)) {
        c.r[4].d[0]=c.r[16].d[0];set32(c.r[31],0x127efcu);c.pc=0x10694cu;
        if(depth<kMaxDepth)dispatch(c,0,depth+1);
        if(c.pc!=0x127efcu)return false;
    }
    projected_hse_complete(c);return true;
}

// The four surface leaves contain only corner/sine/projector and packet
// work. Their callers still execute all resource, texture, blend and scene
// state callbacks. A source-owned continuation retires the final material
// after those callbacks without entering any geometry writer.
inline constexpr std::uint64_t surface_phase=0x5355524600000000ull;
[[nodiscard]] inline bool surface_owned(const Cpu &c,unsigned kind) noexcept {
    const auto route=detail::synchronous() ? detail::armed : detail::continuation.route;
    const auto caller=c.r[31].w[0];
    const auto middle=kind==0 ? 0x179d14u : kind==1 ? 0x179d30u : kind==2 ? 0x179d54u : 0x179d78u;
    const auto outer=kind==0 ? 0x17af74u : kind==1 ? 0x17b038u : kind==2 ? 0x17b07cu : 0x17b0c0u;
    if(kind<2) {
        if(route!=detail::Route::plain && route!=detail::Route::layered && route!=detail::Route::mode5)return false;
    } else if(kind==2) {
        if(route!=detail::Route::vertical && route!=detail::Route::mode5)return false;
    } else if(route!=detail::Route::horizontal)return false;
    return (caller==middle || caller==outer) && detail::resuming(c,0,caller==middle);
}
[[nodiscard]] inline bool surface(Cpu &c,unsigned kind,unsigned depth) {
    const auto retire=at1_geometry::world_material.load(std::memory_order_acquire);
    auto sp=c.r[29].w[0];
    const auto pc=kind==0 ? 0x17b454u : kind==1 ? 0x17b6ccu : kind==2 ? 0x17bb2cu : 0x17bf44u;
    const bool resumed=sp && !(sp&15) && sp<=kRamSize-64 && ld64(sp+32)==(surface_phase|pc);
    if(!resumed) {
        if(!retire || !surface_owned(c,kind))return false;
        const auto actor=c.r[5].w[0],writer=ld32(0xd01850);
        if(!actor || actor>kRamSize-160 || !(ld32(actor+148)&32) || !writer || writer>kRamSize-52 || sp<64 || sp>kRamSize)
            throw std::runtime_error("Resident surface source allocation is invalid");
        std::uint32_t u=4104,v=4104,count=1;
        if(kind>=2) {
            std::uint32_t fcr{};
            const auto scale=ld32(actor+(kind==2 ? 140 : 144));
            const auto width=fp::cvt_w_s(fp::ee::mul(fcr,fp::cvt_s_w(256),scale));
            const auto n=std::bit_cast<std::int32_t>(width);
            count=n>0 ? static_cast<unsigned>(n)*(ld8(c.r[28].w[0]-26615)==1 ? 2u : 1u) : 0;
            if(count>8192)throw std::runtime_error("Resident wave strip interval changed after publication");
            if(count) {
                const auto terminal=(count-1)*256/count*16+24;
                if(kind==2)u=terminal;else v=terminal;
            }
        }
        bool rotated=false;
        if(kind==1)rotated=std::bit_cast<std::int32_t>(c.r[7].w[0]+360u)%360!=0;
        const auto prim=static_cast<unsigned>((ld64(rotated ? 0x992a60 : 0x992a50)>>47)&0x7ffu);
        const auto return_pc=c.r[31].d[0],tex0=c.r[6].d[0];
        sp-=64;set32(c.r[29],sp);
        st64(sp,return_pc);st32(sp+8,writer);st32(sp+12,prim);st64(sp+16,tex0);
        st64(sp+24,std::uint64_t{ld32(actor+116)}|(std::uint64_t{0x3f800000}<<32));
        st64(sp+32,surface_phase|pc);st64(sp+40,(u&0x3fffu)|(std::uint64_t{v&0x3fffu}<<16));
        st32(sp+48,count);
        if(ld32(writer)!=ld32(writer+4)) {
            set32(c.r[4],writer);set32(c.r[31],pc);c.pc=0x10694cu;
            if(depth<kMaxDepth)dispatch(c,0,depth+1);
            if(c.pc!=pc)return true;
        }
    }
    scene_source::MaterialTail tail;
    tail.mask=scene_source::material_prim|scene_source::material_tex0|scene_source::material_rgbaq|scene_source::material_uv;
    tail.prim=ld32(sp+12);tail.tex0=ld64(sp+16);tail.rgbaq=ld64(sp+24);tail.uv=ld64(sp+40);
    if(ld32(sp+48) && (!retire || !retire(c,ld32(sp+8),tail)))
        throw std::runtime_error("Resident surface material retirement failed");
    c.pc=static_cast<std::uint32_t>(ld64(sp));c.r[31].d[0]=ld64(sp);st64(sp+32,0);set32(c.r[29],sp+64);
    detail::record(&detail::WriterCounts::surface_instances);
    return true;
}

} // namespace ps2::at1_effect_graph_cut

#pragma once

#include "ps2/generated.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_authored_effect_ingress.hpp"
#include "at1_geometry.hpp"
#include "at1_actor_projection.hpp"
#include "at1_texture_manager.hpp"
#include <stdexcept>
#include "../../engine/include/at1/effect_modes.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>

namespace ps2::at1_effect_graph_cut {
// Authenticate the source writer that produced an alternative. An older saved
// continuation can still own a retired writer across a guest yield.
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
    if ((route==Route::plain || route==Route::layered || route==Route::mode5) &&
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
    std::uint64_t caller{};
    int guest{-1};
    std::uint32_t next_pc{}, next_sp{};
    std::uint64_t next_ra{};
    std::uint64_t frame{};
    WriterCounts proof{};
    unsigned resumes{};
    Route route{};
    std::uint32_t return_pc{};
    std::shared_ptr<const at1_authored_effect_ingress::Receipt> receipt{};
    bool legacy_cut{};
};
inline thread_local Continuation continuation{};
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
[[nodiscard]] inline bool resuming(const Cpu &c, unsigned child_bytes, bool middle) {
    const auto &p=continuation;
    const auto sp=c.r[29].w[0];
    const auto owner_bytes=p.route==Route::plain ? 0u : p.route==Route::layered ? 1376u :
        p.route==Route::mode5 ? 3248u : 1456u;
    if ((!synchronous() && !resume_dispatch) || p.cpu!=&c || !sp || (sp&15) ||
        std::uint64_t(sp)+child_bytes+128+owner_bytes!=p.root_sp) return false;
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
inline void close_source(bool complete) {
    const auto &receipt=detail::continuation.receipt;
    if(receipt && receipt->close_source)receipt->close_source(*receipt,complete);
}
inline void cancel() noexcept {
    close_source(false);
    detail::continuation={};
    detail::resume_dispatch=false;
}
// A kernel thread ID can be reused before an earlier offer is observed.
// The FIFO retains that offer, but it no longer owns any guest leaves.
inline void discard_thread(int guest) noexcept {
    if(detail::continuation.cpu && detail::continuation.guest==guest)cancel();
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
        // Once the guest leaves this author, other work can observe its
        // partial result or mutate a later part. Publish the canonical prefix.
        close_source(false);
        p.next_pc=c.pc & ~kUnwind;
        p.next_sp=c.r[29].w[0];
        p.next_ra=c.r[31].d[0];
    }
    detail::resume_dispatch=false;
}

// The generated dispatcher owns the real completion boundary, including
// resumed calls. It may never replace a live receipt with a nested one.
[[nodiscard]] inline bool can_begin(const Cpu &c, Author author=Author::wave) noexcept {
    const auto &p=detail::continuation;
    const auto caller=detail::saved(c,8);
    return !p.cpu && (caller==0x1db8e8 || caller==0x130448) && detail::eligible_route(c,author)!=detail::Route::none;
}
inline void finish(const Cpu &c, Author author=Author::wave) {
    auto &p=detail::continuation;
    if ((detail::synchronous() || detail::resume_dispatch) && p.cpu==&c && detail::source_author(p.route)==author && c.r[29].w[0]==p.root_sp &&
        c.r[16].d[0]==p.owner && detail::saved(c,8)==p.caller) {
        close_source(true);
        // A receipt identifies the source offer, not graphics admission or
        // a Present. The writer counts still describe retired legacy leaves.
        if (p.frame) {
            if (p.receipt)
                std::fprintf(stderr,"[authored-writer-complete] frame=%llu clear=%u hse=%u wave=%u resumes=%u receipt=%llu\n",
                    static_cast<unsigned long long>(p.frame),p.proof.clears,p.proof.hse_tags,p.proof.surface_instances,p.resumes,
                    static_cast<unsigned long long>(p.receipt->serial));
            else
                std::fprintf(stderr,"[authored-writer-complete] frame=%llu clear=%u hse=%u wave=%u resumes=%u\n",
                    static_cast<unsigned long long>(p.frame),p.proof.clears,p.proof.hse_tags,p.proof.surface_instances,p.resumes);
        }
        p={};
        detail::resume_dispatch=false;
    }
}
class Scoped {
    detail::Route prior_;
    detail::WriterCounts prior_writers_;
public:
    // Only around the pinned source author whose immutable group was published.
    Scoped(const Cpu &c, at1_authored_effect_ingress::Submission submitted, bool retain_across_yield,
           Author author=Author::wave) noexcept
        : prior_(detail::armed), prior_writers_(detail::writers) {
        detail::armed=submitted.receipt && prior_==detail::Route::none ? detail::eligible_route(c,author) : detail::Route::none;
        detail::writers={};
        if (detail::synchronous() && retain_across_yield && can_begin(c,author)) {
            detail::continuation={&c,c.r[29].w[0],c.r[16].w[0],detail::saved(c,8),
                submitted.guest};
            detail::continuation.receipt=std::move(submitted.receipt);
            detail::continuation.frame=tail_trace::includes(submitted.frame) ? submitted.frame : 0;
            detail::continuation.route=detail::armed;
            detail::continuation.return_pc=c.r[31].w[0];
        }
    }
    ~Scoped() { detail::armed=prior_; detail::writers=prior_writers_; }
    [[nodiscard]] detail::WriterCounts counts() const noexcept { return detail::writers; }
    Scoped(const Scoped &)=delete;
    Scoped &operator=(const Scoped &)=delete;
};

// Old checkpoints resume an already rendered graph with no source scratch.
[[nodiscard]] inline bool clear_owned(const Cpu &c) {
    const auto caller=c.r[31].w[0];
    return detail::continuation.legacy_cut && (caller==0x17ad00 || caller==0x179b38) && detail::resuming(c,0,caller==0x179b38);
}
[[nodiscard]] inline bool restore_owned(const Cpu &c) {
    const auto caller=c.r[31].w[0];
    return detail::continuation.legacy_cut && (caller==0x17ad98 || caller==0x179bcc) && detail::resuming(c,0,caller==0x179bcc);
}

inline std::uint64_t surface_turn_serial(const Cpu &c,bool restore) {
    const auto &request=detail::continuation.receipt;
    if(!request)return 0;
    const auto caller=c.r[31].w[0];
    const auto middle=restore ? 0x179bccu : 0x179b38u;
    const auto outer=restore ? 0x17ad98u : 0x17ad00u;
    return (caller==middle || caller==outer) && detail::resuming(c,0,caller==middle) ? request->serial : 0;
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
[[nodiscard]] inline bool hse_writer(const Cpu &c) {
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
    if(!detail::continuation.legacy_cut || !hse_writer(c) || !at1_geometry::world_material.load(std::memory_order_acquire))return false;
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
    const auto angle=(int(ld16(part+16))+static_cast<std::int16_t>(ld16(actor+132)))%4096;
    const bool rotated=angle!=0 && angle!=4095;
    const auto context_index=unsigned((ld64(rotated ? 0xa76df8 : 0xa76df0)>>56)&1u);
    scene_source::WorldMaterial material;
    auto &policy=material.values.contexts[context_index];
    policy.fields=scene_source::WorldMaterialContext::texture;
    policy.texture_mask=scene_source::material_texture_fields;
    policy.texture_value=ld64(static_cast<unsigned>(descriptor+32))&policy.texture_mask;
    policy.replaces_image=true;
    material.image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    material.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),policy.texture_value);
    const auto publish=at1_geometry::world_material.load(std::memory_order_acquire);
    if(!publish || !publish(c,c.r[16].w[0],material))throw std::runtime_error("Resident hse material publication failed");
    st32(c.r[29].w[0]+44,0);
    detail::record(&detail::WriterCounts::hse_tags);
}

// Direct HSE shares the same persistent unit mesh, with a raw world camera.
// Preserve its original resource calls and cumulative context side effects;
// local corner projection and all three packet writers are retired together.
[[nodiscard]] inline bool projected_hse_writer(const Cpu &c) {
    const auto route=detail::synchronous() ? detail::armed : detail::continuation.route;
    if(detail::saved(c,296)!=0x127a58)return false;
    const auto caller=detail::saved(c,352+72);
    if(route==detail::Route::mode5)
        return caller==0x17aff8 && detail::saved(c,352+80+104)==0x17f030 && detail::resuming(c,352+80,false);
    if(route!=detail::Route::plain && route!=detail::Route::layered)return false;
    const bool middle=caller==0x179a80;
    return (middle || (route==detail::Route::layered && caller==0x17aff8)) && detail::resuming(c,352+80,middle);
}
[[nodiscard]] inline bool projected_hse_active(const Cpu &c) noexcept {
    return at1_actor_projection::uses_material(c,at1_actor_projection::MaterialRoute::effect_graph);
}
[[nodiscard]] inline bool projected_hse_prepare(Cpu &c) {
    if(!detail::continuation.legacy_cut || !projected_hse_writer(c) || !at1_geometry::world_material.load(std::memory_order_acquire))return false;
    const auto actor=c.r[20].w[0];
    const auto *part=at1_actor_projection::current_source(c);
    if(!part)
        throw std::runtime_error("Resident projected HSE source allocation is invalid");
    const auto image=static_cast<std::int16_t>(ld16(actor+52+((part->flags>>13)&62)));
    if(image<0)throw std::runtime_error("Resident projected HSE source image changed after publication");
    set32(c.r[21],static_cast<unsigned>(image));set32(c.r[2],0);
    at1_actor_projection::set_part_dimensions(c,*part);
    at1_actor_projection::material_route(c,at1_actor_projection::MaterialRoute::effect_graph);
    return true;
}
inline void projected_hse_complete(Cpu &c) {
    if(!projected_hse_active(c))throw std::runtime_error("Resident projected HSE continuation lost its source phase");
    const auto actor=c.r[20].w[0],context=c.r[30].w[0];
    const auto *part=at1_actor_projection::current_source(c);
    if(!part)throw std::runtime_error("Resident projected HSE source allocation is invalid");
    const auto image=static_cast<unsigned>(static_cast<std::int16_t>(ld16(actor+52+((part->flags>>13)&62))));
    const auto descriptor=std::uint64_t{0xadeae0}+std::uint64_t{320}*image;
    if(image>32767 || descriptor>kRamSize-320u || context>kRamSize-1160)
        throw std::runtime_error("Resident projected HSE material descriptor is invalid");
    const auto angle=(int(part->rotation)+static_cast<std::int16_t>(ld16(actor+132)))%4096;
    const bool rotated=angle!=0 && angle!=4095;
    const auto context_index=unsigned((ld64(!rotated && ld32(context+1156) ? 0xa76e28 : 0xa76e30)>>56)&1u);
    scene_source::WorldMaterial material;
    auto &policy=material.values.contexts[context_index];
    policy.fields=scene_source::WorldMaterialContext::texture;
    policy.texture_mask=scene_source::material_texture_fields;
    policy.texture_value=ld64(static_cast<unsigned>(descriptor+32))&policy.texture_mask;
    policy.replaces_image=true;
    material.image_source=at1_texture_manager::image_source(static_cast<unsigned>(descriptor));
    material.palette_source=at1_texture_manager::palette_source(static_cast<unsigned>(descriptor),policy.texture_value);
    const auto publish=at1_geometry::world_material.load(std::memory_order_acquire);
    if(!publish || !publish(c,c.r[16].w[0],material))throw std::runtime_error("Resident projected_hse material publication failed");
    at1_actor_projection::material_route(c,at1_actor_projection::MaterialRoute::regular);
    set32(c.r[14],at1_actor_projection::ordinal(c));
    detail::record(&detail::WriterCounts::hse_tags);
}

// The four source leaves can be elided only when the complete authored
// graph has already rendered them. Other routes use native surface geometry.
[[nodiscard]] inline bool surface_writer(const Cpu &c,unsigned kind,std::uint64_t caller,unsigned child_bytes) {
    const auto route=detail::synchronous() ? detail::armed : detail::continuation.route;
    const auto middle=kind==0 ? 0x179d14u : kind==1 ? 0x179d30u : kind==2 ? 0x179d54u : 0x179d78u;
    const auto outer=kind==0 ? 0x17af74u : kind==1 ? 0x17b038u : kind==2 ? 0x17b07cu : 0x17b0c0u;
    if(kind<2) {
        if(route!=detail::Route::plain && route!=detail::Route::layered && route!=detail::Route::mode5)return false;
    } else if(kind==2) {
        if(route!=detail::Route::vertical && route!=detail::Route::mode5)return false;
    } else if(route!=detail::Route::horizontal)return false;
    return (caller==middle || caller==outer) && detail::resuming(c,child_bytes,caller==middle);
}

inline bool surface_owned(const Cpu &c,unsigned kind) {
    return detail::continuation.legacy_cut && surface_writer(c,kind,c.r[31].w[0],0);
}
inline auto hse_alternative(const Cpu &c,bool projected) {
    const auto &token=detail::continuation.receipt;
    return token && (projected ? projected_hse_writer(c) : hse_writer(c)) ? token : nullptr;
}
// 1119F0 / 111F58 consume the completed corners. Prove the exact source
// call, including a rotated leaf delegating its zero-angle case.
inline auto surface_alternative(const Cpu &c) {
    const auto &token=detail::continuation.receipt;
    if(!token)return decltype(detail::continuation.receipt){};
    unsigned kind{},bytes{},saved_ra{};
    switch(c.r[31].w[0]) {
    case 0x17b6c0: bytes=112;saved_ra=96;break;
    case 0x17bb0c: kind=1;bytes=208;saved_ra=184;break;
    case 0x17bef0: kind=2;bytes=208;saved_ra=168;break;
    case 0x17c308: kind=3;bytes=208;saved_ra=168;break;
    default: return decltype(detail::continuation.receipt){};
    }
    auto caller=detail::saved(c,saved_ra);
    if(!kind && caller==0x17b71c) {
        kind=1;caller=detail::saved(c,bytes+184);bytes+=208;
    }
    return surface_writer(c,kind,caller,bytes) ? token : nullptr;
}

} // namespace ps2::at1_effect_graph_cut

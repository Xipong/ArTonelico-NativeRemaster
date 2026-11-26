#pragma once

#include "ps2/memory.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "at1_scene_epoch.hpp"
#include "../../engine/include/at1/effect_projection.hpp"
#include "../../engine/include/at1/effect_modes.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>

namespace ps2::at1_effect_graph_cut {
// Source-bound authored-effect writer retirement. This is not a renderer admission
// or a GIF filter. The caller owns the entire graph and the native stage.
// Across a yield only an authenticated guest stack may recover ownership.
enum class Author { wave, mode5, plain, layered, external, offset };
inline constexpr std::uint64_t observed_flags=0x6464445444460f80ULL;
inline constexpr std::uint64_t wave_tag=0x60ab400000008001ULL, wave_regs=0xffffffffff535361ULL;
inline constexpr std::uint64_t hse_sprite_regs=0xffffffffff434316ULL, hse_quad_regs=0xffffff4343434316ULL;
inline constexpr std::uint64_t projected_hse_sprite_regs=0xffffffffff535316ULL;
inline constexpr std::uint64_t projected_hse_quad_regs=0xffffff5353535316ULL;
namespace detail {
enum class Route { none, horizontal, vertical, mode5, plain, layered, external, offset };
[[nodiscard]] constexpr Author source_author(Route route) noexcept {
    switch (route) {
    case Route::mode5: return Author::mode5;
    case Route::plain: return Author::plain;
    case Route::layered: return Author::layered;
    case Route::external: return Author::external;
    case Route::offset: return Author::offset;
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
    } else if (author==Author::external) {
        if (::at1::effect_recipe::external_mode(mode) && (flags&0x100) && c.r[31].d[0]==0x17f26c)
            route=Route::external;
    } else if (author==Author::offset) {
        if (::at1::effect_recipe::offset_mode(mode) && (flags&0x100) && c.r[31].d[0]==0x17f25c &&
            ld64(0x94b530)==wave_tag && ld64(0x94b538)==wave_regs) route=Route::offset;
    } else if (::at1::effect_recipe::wave_mode(mode,ld32(effect+24)) && flags==observed_flags) {
        const bool vertical=::at1::effect_recipe::vertical_wave_mode(mode);
        if (c.r[5].d[0]==(vertical ? 0u : 1u)) route=vertical ? Route::vertical : Route::horizontal;
    }
    if ((route==Route::plain || route==Route::layered) &&
        (ld64(0xa76e28)!=wave_tag || ld64(0xa76e30)!=0xa0aa400000008001ULL ||
         ld64(0xa76e38)!=projected_hse_quad_regs)) return Route::none;
    if ((route==Route::external || route==Route::offset) &&
        (ld64(0x94b540)!=wave_tag || ld64(0x94b548)!=wave_regs)) return Route::none;
    return route!=Route::none && ld64(0x992a50)==wave_tag && ld64(0x992a58)==wave_regs &&
        ld64(0xa76df0)==0x60bb400000008001ULL && ld64(0xa76df8)==0xa0ba400000008001ULL &&
        ld64(0xa76e00)==hse_quad_regs ? route : Route::none;
}
inline thread_local Route armed=Route::none;
[[nodiscard]] inline bool synchronous() noexcept { return armed!=Route::none; }
struct WaveCalls {
    std::uint32_t projected_return, wrapper_return, middle_return, saved_band;
};
[[nodiscard]] constexpr WaveCalls wave_calls(bool vertical) noexcept {
    // The two 208-byte strip builders use different loop registers. Their
    // common 112-byte projector saves r17 at +88 and r18 at +96.
    return vertical ? WaveCalls{0x17be5c,0x17b07c,0x179d54,88}
                    : WaveCalls{0x17c274,0x17b0c0,0x179d78,96};
}

struct WriterCounts {
    unsigned clear_xyz{}, hse_tags{}, wave_writes{}, projected_vertices{}, projection_misses{}, fan_tags{}, overlay_tags{};
};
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
    bool reported_wave_refusal{};
    ::at1::effect_projection::ProjectionBatch projection{};
    std::size_t projection_wave{};
    Route route{};
    std::uint32_t return_pc{};
};
inline thread_local Continuation continuation{};
inline thread_local int admitted_guest=-1;
inline thread_local std::uint64_t admitted_frame=0;
inline thread_local ::at1::effect_projection::ProjectionBatch admitted_projection{};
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
[[nodiscard]] inline Route route() noexcept { return synchronous() ? armed : continuation.route; }

// The two remaining HSE wrappers have distinct frames, allocations and
// consumers. Require their complete source stack even without a yield: a
// common painter or sprite writer called by another author cannot borrow
// this native admission. No packet contents establish this ownership.
[[nodiscard]] inline bool special_frame(const Cpu &c,unsigned child_bytes,Route expected) noexcept {
    const auto &p=continuation;
    const auto sp=c.r[29].w[0];
    const bool external=expected==Route::external;
    const auto bytes=external ? 64u : 224u;
    if ((expected!=Route::external && expected!=Route::offset) || route()!=expected ||
        (!synchronous() && !resume_dispatch) || p.cpu!=&c || p.route!=expected || !sp || (sp&15) ||
        std::uint64_t(sp)+child_bytes+bytes+16!=p.root_sp ||
        p.layout!=gs::authored_scene::layout.load(std::memory_order_acquire)) return false;
    const auto wrapper=sp+child_bytes;
    return saved_at(wrapper,external ? 48u : 200u)==(external ? 0x17f0b0u : 0x17f078u) &&
        saved_at(wrapper,external ? 0u : 128u)==p.owner &&
        saved_at(wrapper+bytes,0)==(external ? 0x17f26cu : 0x17f25cu) &&
        saved_at(p.root_sp,8)==p.caller;
}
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
[[nodiscard]] constexpr std::uint64_t no_kick(std::uint64_t regs, unsigned n) noexcept {
    for (unsigned i=0;i<n;++i) {
        const auto reg=(regs>>(4*i))&15;
        if (reg==4 || reg==5) regs|=std::uint64_t{8}<<(4*i); // XYZ(F)2 -> XYZ(F)3
    }
    return regs;
}
}

[[nodiscard]] inline bool pending() noexcept { return detail::continuation.cpu!=nullptr; }
inline void cancel() noexcept {
    detail::continuation={}; detail::resume_dispatch=false; detail::admitted_guest=-1; detail::admitted_frame=0;
    detail::admitted_projection={};
}
inline void stage_guest(int guest,std::uint64_t frame=0,::at1::effect_projection::ProjectionBatch projection={}) noexcept {
    detail::admitted_guest=guest;
    detail::admitted_frame=tail_trace::includes(frame) ? frame : 0;
    detail::admitted_projection=std::move(projection);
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
        if (p.frame) std::fprintf(stderr,"[authored-writer-complete] frame=%llu clear=%u hse=%u wave=%u resumes=%u projected_vertices=%u projection_misses=%u fan=%u overlay=%u\n",
            static_cast<unsigned long long>(p.frame),p.proof.clear_xyz,p.proof.hse_tags,p.proof.wave_writes,p.resumes,
            p.proof.projected_vertices,p.proof.projection_misses,p.proof.fan_tags,p.proof.overlay_tags);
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
            detail::continuation.projection=std::move(detail::admitted_projection);
            detail::continuation.route=detail::armed;
            detail::continuation.return_pc=c.r[31].w[0];
        }
    }
    ~Scoped() { detail::armed=prior_; detail::writers=prior_writers_; }
    [[nodiscard]] detail::WriterCounts counts() const noexcept { return detail::writers; }
    Scoped(const Scoped &)=delete;
    Scoped &operator=(const Scoped &)=delete;
};

// Before the first VU operation for one vertex at 0x158758. The original
// LDQ, SQ, EE culling, branch/delay slots and instruction charges still run.
// The index only narrows the search; raw VF4/VF20-23/VF0.w prove identity.
[[nodiscard]] inline bool reuse_projected_vertex(Cpu &c) noexcept {
    auto &p=detail::continuation;
    const auto &batch=p.projection;
    if (p.route!=detail::Route::horizontal && p.route!=detail::Route::vertical &&
        p.route!=detail::Route::mode5) return false;
    const bool composite=p.route==detail::Route::mode5;
    const auto calls=detail::wave_calls(p.route!=detail::Route::horizontal);
    if (batch.waves.empty() || c.r[31].d[0]!=0x158038 || detail::saved(c,104)!=calls.projected_return) return false;
    const auto wave=detail::saved(c,112+168);
    // Mode 5 owns the same vertical-band leaf through its own 3248-byte
    // composite frame. Its separate plain surface sprite (0x17b62c) has no
    // retained band result and must execute the original arithmetic.
    if ((wave!=calls.wrapper_return && (composite || wave!=calls.middle_return)) ||
        !detail::resuming(c,112+208,wave==calls.middle_return)) return false;
    const auto band=detail::saved(c,calls.saved_band); // author's band, not the projector's lane counter
    const auto lane=c.r[12].d[0];
    auto &v=c.vu0;
    if (lane<2 && band<8192 && c.r[6].d[0]==2 && v.vf[0].w[3]==0x3f800000 &&
        std::memcmp(v.vf+20,&batch.matrix,sizeof batch.matrix)==0) {
        const auto lookup=[&](std::size_t i) -> const ::at1::effect_projection::LaneState * {
            const auto &candidate=batch.waves[i];
            if (band>=candidate.size()) return nullptr;
            const auto &state=candidate[band][lane];
            return std::memcmp(&v.vf[4],&state.local,sizeof(Reg128))==0 ? &state : nullptr;
        };
        auto i=p.projection_wave;
        auto *state=lookup(i);
        if (!state) for (i=0;i<batch.waves.size();++i) {
            if (i!=p.projection_wave && (state=lookup(i))) break;
        }
        if (state) {
            p.projection_wave=i;
            v.acc=std::bit_cast<Reg128>(state->acc);
            v.vf[5]=std::bit_cast<Reg128>(state->divided);
            v.vf[6]=std::bit_cast<Reg128>(state->fixed);
            v.q=state->q;
            v.mac=state->mac;
            // The block overwrites low status and only ORs the six sticky bits.
            v.status=(v.status&0xfc0u)|state->status;
            detail::record(&detail::WriterCounts::projected_vertices);
            return true;
        }
    }
    detail::record(&detail::WriterCounts::projection_misses);
    return false;
}

// 0x33d8c8, PACKED A+D addresses at builder output +56 and +72.
// The first clear tag (FRAME/ZBUF/TEST/SCISSOR) and the geometry tag's
// PRIM and TEST stores stay identical; XYZ3 still updates the assembler.
[[nodiscard]] inline std::uint64_t clear_address(const Cpu &c, std::uint64_t reg) noexcept {
    if (reg!=5) return reg;
    const auto route=detail::route();
    if (route==detail::Route::external) {
        const bool outer=c.r[31].d[0]==0x17b324 && detail::saved(c,88)==0x17aa60 &&
            detail::special_frame(c,96,route);
        const bool inner=c.r[31].d[0]==0x182fcc && detail::saved(c,88)==0x306f60 &&
            detail::saved(c,96+32)==0x3066dc && detail::saved(c,96+48+136)==0x17aa6c &&
            detail::special_frame(c,96+48+144,route);
        if (!outer && !inner) return reg;
    } else if (route==detail::Route::offset) {
        if (c.r[31].d[0]!=0x17b324 || detail::saved(c,88)!=0x179fcc ||
            !detail::special_frame(c,96,route)) return reg;
    } else {
    if (c.r[31].d[0]!=0x17b324) return reg;
    const auto paint=detail::saved(c,88);
    if (!detail::synchronous() && !((paint==0x17ad00 || paint==0x179b38) && detail::resuming(c,96,paint==0x179b38))) return reg;
    }
    detail::record(&detail::WriterCounts::clear_xyz);
    return 13;
}

// 0x126790 (sprite) and 0x126abc (oriented part), descriptor stores at +8.
// This leaf retains palette/TEX0, per-part residency/reference updates,
// queue accounting, geometry and TEXA/TEST state. No projected HSE owner.
[[nodiscard]] inline std::uint64_t hse_regs(const Cpu &c,std::uint64_t regs) noexcept {
    const auto caller=detail::saved(c,120);
    const auto route=detail::route();
    if (route==detail::Route::external) {
        if (caller!=0x306f68 || detail::saved(c,144+32)!=0x3066dc ||
            detail::saved(c,144+48+136)!=0x17aa6c || !detail::special_frame(c,144+48+144,route)) return regs;
    } else if (route==detail::Route::offset) {
        if (caller!=0x17a058 || !detail::special_frame(c,144,route)) return regs;
    } else {
    if (caller!=0x17ad90 && caller!=0x179bc4 && caller!=0x17b00c && caller!=0x179a90) return regs;
    if (!detail::synchronous() && !detail::resuming(c,144,caller==0x179a90 || caller==0x179bc4)) return regs;
    }
    if (regs==hse_sprite_regs) { detail::record(&detail::WriterCounts::hse_tags); return detail::no_kick(regs,6); }
    if (regs==hse_quad_regs) { detail::record(&detail::WriterCounts::hse_tags); return detail::no_kick(regs,10); }
    return regs;
}

// The opaque direct branch has no scratch paint/composite. Its 0x127a0c
// wrapper and 352-byte projected-HSE frame still own matrix changes, texture
// residency and source arithmetic. Retire only their three descriptor stores;
// another user of the common HSE writer cannot borrow the native receipt.
[[nodiscard]] inline std::uint64_t projected_hse_regs(const Cpu &c,std::uint64_t regs) noexcept {
    const auto route=detail::synchronous() ? detail::armed : detail::continuation.route;
    if ((route!=detail::Route::plain && route!=detail::Route::layered) ||
        detail::saved(c,296)!=0x127a58) return regs;
    const auto caller=detail::saved(c,352+72);
    const bool middle=caller==0x179a80;
    if ((!middle && (route!=detail::Route::layered || caller!=0x17aff8)) ||
        !detail::resuming(c,352+80,middle)) return regs;
    if (regs==projected_hse_sprite_regs) {
        detail::record(&detail::WriterCounts::hse_tags);
        return detail::no_kick(regs,6);
    }
    if (regs==projected_hse_quad_regs) {
        detail::record(&detail::WriterCounts::hse_tags);
        return detail::no_kick(regs,10);
    }
    return regs;
}

// At 0x15806c transform the store operand, not the destination. The original
// SQ still owns alignment and address translation, including scratchpad DMA.
// Only the acknowledged author/axis's original callers own this tag.
// Mode 5 has a second projected surface writer; a shared vertical wave does not.
// Preserve TEX0/ST/colour state and vertex-assembler updates; the scene's
// following guest producers can still depend on the inherited registers.
[[nodiscard]] inline Reg128 projected_wave_tag(const Cpu &c,Reg128 value,std::uint32_t cursor) noexcept {
    const auto caller=detail::saved(c,104);
    const auto route=detail::synchronous() ? detail::armed : detail::continuation.route;
    if (route==detail::Route::none) return value;
    if (route==detail::Route::external || route==detail::Route::offset) {
        if (caller!=0x17b62c || detail::saved(c,112+96)!=(route==detail::Route::external ? 0x17ab14u : 0x17a2bcu) ||
            !detail::special_frame(c,112+112,route)) return value;
    } else if (route==detail::Route::plain || route==detail::Route::layered) {
        if (caller!=0x17b62c) return value;
        const auto paint=detail::saved(c,112+96);
        // Both the direct branch and the layered middle select plain sprite
        // 0x17b454; the wrappers use its own distinct continuation.
        if (paint!=0x179d14 && (route==detail::Route::plain || paint!=0x17af74)) return value;
        if (!detail::synchronous() && !detail::resuming(c,112+112,paint==0x179d14)) return value;
    } else if (route==detail::Route::mode5) {
        if (caller!=0x17be5c && caller!=0x17b62c) return value;
        if (!detail::synchronous()) {
            const bool wave=caller==0x17be5c;
            if (detail::saved(c,112+(wave ? 168 : 96))!=(wave ? 0x17b07cu : 0x17af74u) ||
                !detail::resuming(c,112+(wave ? 208 : 112),false)) return value;
        }
    } else {
        const auto calls=detail::wave_calls(route==detail::Route::vertical);
        if (caller!=calls.projected_return) return value;
        if (!detail::synchronous()) {
            const auto wave=detail::saved(c,112+168);
            if ((wave!=calls.wrapper_return && wave!=calls.middle_return) ||
                !detail::resuming(c,112+208,wave==calls.middle_return)) return value;
        }
    }
    const auto header=value.d[0], descriptor=value.d[1];
    if (header==wave_tag && descriptor==wave_regs) {
        value.d[1]=detail::no_kick(wave_regs,6);
        detail::record(&detail::WriterCounts::wave_writes);
    } else if (auto &p=detail::continuation;p.frame && !p.reported_wave_refusal) {
        p.reported_wave_refusal=true;
        std::fprintf(stderr,"[authored-writer-refused] frame=%llu writer=projected-tag cursor=%08x header=%016llx regs=%016llx\n",
            static_cast<unsigned long long>(p.frame),cursor,static_cast<unsigned long long>(header),
            static_cast<unsigned long long>(descriptor));
    }
    return value;
}

// 0x3068b4's UV/XYZ2 fan descriptor. The original projected vertex loop,
// ordered radial updates, frame restores and point/context releases remain.
[[nodiscard]] inline std::uint64_t external_regs(const Cpu &c,std::uint64_t regs) noexcept {
    if (regs!=0x53 || detail::saved(c,136)!=0x17aa6c ||
        c.r[21].d[0]!=std::uint64_t(detail::continuation.owner)+192 ||
        !detail::special_frame(c,144,detail::Route::external)) return regs;
    detail::record(&detail::WriterCounts::fan_tags);
    return 0xd3;
}

// 0x111928 is shared by ordinary textured sprites. Only the offset owner's
// DATE overlay has this caller, helper frame and dispatcher completion.
[[nodiscard]] inline Reg128 offset_sprite_tag(const Cpu &c,Reg128 value) noexcept {
    if (detail::saved(c,32)!=0x17a148 || !detail::special_frame(c,48,detail::Route::offset) ||
        value.d[0]!=wave_tag || value.d[1]!=wave_regs) return value;
    value.d[1]=detail::no_kick(wave_regs,6);
    detail::record(&detail::WriterCounts::overlay_tags);
    return value;
}

// The final surface consumer also has a screen-coordinate branch at
// 0x111a4c. It retains its original payload and source helper epilogue.
[[nodiscard]] inline Reg128 special_surface_tag(const Cpu &c,Reg128 value) noexcept {
    const auto route=detail::route();
    if ((route!=detail::Route::external && route!=detail::Route::offset) ||
        detail::saved(c,40)!=0x17b6c0 ||
        detail::saved(c,48+96)!=(route==detail::Route::external ? 0x17ab14u : 0x17a2bcu) ||
        !detail::special_frame(c,48+112,route) || value.d[0]!=wave_tag || value.d[1]!=wave_regs) return value;
    value.d[1]=detail::no_kick(wave_regs,6);
    detail::record(&detail::WriterCounts::wave_writes);
    return value;
}

// Live-proved at the effective projected writer's conditional branch, before
// its first packet store. Only this retail wave builder invokes the leaf with
// its axis-specific return address in the admitted synchronous scope. State writers,
// unrelated projector callers and the original common epilogue are unchanged.
[[nodiscard]] inline bool suppress_projected_wave(const Cpu &c) noexcept {
    const auto route=detail::armed;
    if ((route!=detail::Route::horizontal && route!=detail::Route::vertical) ||
        detail::saved(c,104)!=detail::wave_calls(route==detail::Route::vertical).projected_return) return false;
    detail::record(&detail::WriterCounts::wave_writes);
    return true;
}
} // namespace ps2::at1_effect_graph_cut

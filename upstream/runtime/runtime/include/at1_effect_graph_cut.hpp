#pragma once

#include "ps2/memory.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "at1_scene_epoch.hpp"
#include "../../engine/include/at1/effect_projection.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>

namespace ps2::at1_effect_graph_cut {
// Source-bound authored-wave writer retirement. This is not a renderer admission
// or a GIF filter. The caller owns the entire graph and the native stage.
// Across a yield only an authenticated guest stack may recover ownership.
inline constexpr std::uint64_t observed_flags=0x6464445444460f80ULL;
inline constexpr std::uint64_t wave_tag=0x60ab400000008001ULL, wave_regs=0xffffffffff535361ULL;
inline constexpr std::uint64_t hse_sprite_regs=0xffffffffff434316ULL, hse_quad_regs=0xffffff4343434316ULL;
[[nodiscard]] inline bool eligible(const Cpu &c) noexcept {
    const auto effect=c.r[4].w[0];
    if (!effect || (effect&7) || effect>kRamSize-264 ||
        c.r[4].d[0]!=effect || c.r[16].d[0]!=effect) return false;
    const auto mode=ld32(effect+20);
    // Mode 5 can reach this owner only through the private qualification
    // hook. Its complete typed recipe has already refused unowned consumers.
    const bool source=mode==17 ? c.r[5].d[0]==1 && ld64(effect+256)==observed_flags :
        mode==5 && (ld64(effect+256)&0x100)!=0;
    return source &&
        ld64(0x992a50)==wave_tag && ld64(0x992a58)==wave_regs &&
        ld64(0xa76df0)==0x60bb400000008001ULL && ld64(0xa76df8)==0xa0ba400000008001ULL &&
        ld64(0xa76e00)==hse_quad_regs;
}
namespace detail {
inline thread_local bool armed=false;
inline thread_local unsigned armed_mode{};
struct WriterCounts { unsigned clear_xyz{}, hse_tags{}, wave_writes{}, projected_vertices{}, projection_misses{}; };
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
    unsigned mode{};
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
[[nodiscard]] inline bool resuming(const Cpu &c, unsigned child_bytes, bool middle) noexcept {
    const auto &p=continuation;
    const auto sp=c.r[29].w[0];
    const auto owner_bytes=p.mode==5 ? 3248u : 1456u;
    if ((!armed && !resume_dispatch) || p.cpu!=&c || !sp || (sp&15) || std::uint64_t(sp)+child_bytes+128+owner_bytes!=p.root_sp ||
        p.layout!=gs::authored_scene::layout.load(std::memory_order_acquire)) return false;
    const auto wrap=sp+child_bytes, owner=wrap+128;
    const auto continuation_pc=saved_at(wrap,104);
    // 0x17ea7c saves the dispatcher's owner in r16 before changing r16 to
    // owner+44 and r17 to owner. The saved r17 is an unrelated caller value.
    if (p.mode==5) return !middle && (continuation_pc==0x17ec84 || continuation_pc==0x17f030) &&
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
[[nodiscard]] inline bool can_begin(const Cpu &c) noexcept {
    auto &p=detail::continuation;
    if (p.cpu && p.layout!=gs::authored_scene::layout.load(std::memory_order_acquire)) p={};
    const auto caller=detail::saved(c,8);
    return !p.cpu && (caller==0x1db8e8 || caller==0x130448) && eligible(c);
}
inline void finish(const Cpu &c) noexcept {
    auto &p=detail::continuation;
    if ((detail::armed || detail::resume_dispatch) && p.cpu==&c && c.r[29].w[0]==p.root_sp &&
        c.r[16].d[0]==p.owner && detail::saved(c,8)==p.caller) {
        if (p.frame) std::fprintf(stderr,"[authored-writer-complete] frame=%llu clear=%u hse=%u wave=%u resumes=%u projected_vertices=%u projection_misses=%u\n",
            static_cast<unsigned long long>(p.frame),p.proof.clear_xyz,p.proof.hse_tags,p.proof.wave_writes,p.resumes,
            p.proof.projected_vertices,p.proof.projection_misses);
        p={};
        detail::resume_dispatch=false;
    }
}
class Scoped {
    bool prior_;
    unsigned prior_mode_;
    detail::WriterCounts prior_writers_;
public:
    // Only around a pinned mode-17 or qualification mode-5 author call.
    Scoped(const Cpu &c, bool staged, bool retain_across_yield=false) noexcept
        : prior_(detail::armed), prior_mode_(detail::armed_mode), prior_writers_(detail::writers) {
        detail::armed=staged && !prior_ && eligible(c);
        detail::armed_mode=detail::armed ? ld32(c.r[4].w[0]+20) : 0;
        detail::writers={};
        if (detail::armed && retain_across_yield && can_begin(c)) {
            detail::continuation={&c,c.r[29].w[0],c.r[4].w[0],detail::saved(c,8),
                gs::authored_scene::layout.load(std::memory_order_acquire),std::exchange(detail::admitted_guest,-1)};
            detail::continuation.frame=std::exchange(detail::admitted_frame,0);
            detail::continuation.projection=std::move(detail::admitted_projection);
            detail::continuation.mode=detail::armed_mode;
        }
    }
    ~Scoped() { detail::armed=prior_; detail::armed_mode=prior_mode_; detail::writers=prior_writers_; }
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
    if (batch.waves.empty() || c.r[31].d[0]!=0x158038 || detail::saved(c,104)!=0x17c274) return false;
    const auto wave=detail::saved(c,112+168);
    if ((wave!=0x17b0c0 && wave!=0x179d78) || !detail::resuming(c,112+208,wave==0x179d78)) return false;
    const auto band=detail::saved(c,96); // author's saved r18, not the projector's lane counter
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
    if (c.r[31].d[0]!=0x17b324 || reg!=5) return reg;
    const auto paint=detail::saved(c,88);
    if (!detail::armed && !((paint==0x17ad00 || paint==0x179b38) && detail::resuming(c,96,paint==0x179b38))) return reg;
    detail::record(&detail::WriterCounts::clear_xyz);
    return 13;
}

// 0x126790 (sprite) and 0x126abc (oriented part), descriptor stores at +8.
// This leaf retains palette/TEX0, per-part residency/reference updates,
// queue accounting, geometry and TEXA/TEST state. No projected HSE owner.
[[nodiscard]] inline std::uint64_t hse_regs(const Cpu &c,std::uint64_t regs) noexcept {
    const auto caller=detail::saved(c,120);
    if (caller!=0x17ad90 && caller!=0x179bc4 && caller!=0x17b00c && caller!=0x179a90) return regs;
    if (!detail::armed && !detail::resuming(c,144,caller==0x179a90 || caller==0x179bc4)) return regs;
    if (regs==hse_sprite_regs) { detail::record(&detail::WriterCounts::hse_tags); return detail::no_kick(regs,6); }
    if (regs==hse_quad_regs) { detail::record(&detail::WriterCounts::hse_tags); return detail::no_kick(regs,10); }
    return regs;
}

// At 0x15806c transform the store operand, not the destination. The original
// SQ still owns alignment and address translation, including scratchpad DMA.
// Only the acknowledged effect's original wave/surface callers own this tag:
// mode 17 returns to 0x17c274; mode 5 to 0x17be5c or 0x17b62c.
// Preserve TEX0/ST/colour state and vertex-assembler updates; the scene's
// following guest producers can still depend on the inherited registers.
[[nodiscard]] inline Reg128 projected_wave_tag(const Cpu &c,Reg128 value,std::uint32_t cursor) noexcept {
    const auto caller=detail::saved(c,104);
    const auto mode=detail::armed ? detail::armed_mode : detail::continuation.mode;
    if (mode==5 ? (caller!=0x17be5c && caller!=0x17b62c) : caller!=0x17c274) return value;
    if (!detail::armed) {
        if (mode==5) {
            const bool wave=caller==0x17be5c;
            if (detail::saved(c,112+(wave ? 168 : 96))!=(wave ? 0x17b07cu : 0x17af74u) ||
                !detail::resuming(c,112+(wave ? 208 : 112),false)) return value;
        } else {
            const auto wave=detail::saved(c,112+168);
            if ((wave!=0x17b0c0 && wave!=0x179d78) || !detail::resuming(c,112+208,wave==0x179d78)) return value;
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

// Live-proved at the effective projected writer's conditional branch, before
// its first packet store. Only this retail wave builder invokes the leaf with
// return address 0x17c274 in the admitted synchronous scope. State writers,
// unrelated projector callers and the original common epilogue are unchanged.
[[nodiscard]] inline bool suppress_projected_wave(const Cpu &c) noexcept {
    if (!detail::armed || detail::saved(c,104)!=0x17c274) return false;
    detail::record(&detail::WriterCounts::wave_writes);
    return true;
}
} // namespace ps2::at1_effect_graph_cut

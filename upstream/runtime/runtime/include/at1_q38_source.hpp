#pragma once

#include "ps2/scratch_revision.hpp"
#include "at1_scene_source.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

namespace ps2::q38_source {
inline constexpr unsigned qwords = 7, size = qwords*16, bank_size = 8192;
inline constexpr std::uint64_t tag = 0x60bb400000008001ull, regs = 0xffffffffff434361ull;

struct Revisions {
    std::array<scratch_revision::LaneSnapshot, size/8> lanes{};
    bool capture(unsigned at) noexcept {
        if ((at&15u) || at>scratch_revision::size-size) return false;
        for (unsigned i=0;i<lanes.size();++i) {
            lanes[i]=scratch_revision::snapshot64(at+8*i);
            if (!lanes[i].epoch) return false;
        }
        return true;
    }
    bool current() const noexcept {
        for (const auto &s:lanes) if (!scratch_revision::matches64(s)) return false;
        return true;
    }
    bool written_since(const Revisions &prior) const noexcept {
        for (unsigned i=0;i<lanes.size();++i)
            if (!lanes[i].epoch || lanes[i].epoch!=prior.lanes[i].epoch || lanes[i].offset!=prior.lanes[i].offset ||
                lanes[i].revision<=prior.lanes[i].revision) return false;
        return true;
    }
};
struct Vertex { std::uint32_t x,y,z,u,v; };
struct Receipt {
    std::uint64_t invocation{}, epoch{}, tex0{};
    scene_source::ImageSource image_source;
    scene_source::PaletteSource palette_source;
    std::uint32_t ordinal{}, bank{}, at{}, offset{};
    std::array<Vertex,2> lower{};
    std::array<std::uint32_t,4> pack_rgba{}; // original writer inputs, not a palette/alpha receipt
    std::array<std::uint8_t,size> packet{};
};
struct Pending { Receipt receipt{}; Revisions revisions{}; };
inline thread_local Pending pending; // EE only, retired before the bytes leave DMA
inline std::atomic<std::uint64_t> epoch{1};
inline void invalidate() noexcept {
    auto e=epoch.load(std::memory_order_relaxed);
    while (e!=UINT64_MAX && !epoch.compare_exchange_weak(e,e+1,std::memory_order_release,std::memory_order_relaxed)) {}
}
inline bool current(const Receipt &r) noexcept {
    return r.invocation && r.ordinal && r.epoch && r.epoch!=UINT64_MAX && r.epoch==epoch.load(std::memory_order_acquire);
}
template<class T> inline T word(const std::uint8_t *p) noexcept { T out; std::memcpy(&out,p,sizeof out); return out; }
inline bool packed(std::span<const std::uint8_t> bytes) noexcept {
    return bytes.size()>=size && word<std::uint64_t>(bytes.data())==tag && word<std::uint64_t>(bytes.data()+8)==regs;
}
inline bool exact(const Receipt &r, std::span<const std::uint8_t> stream) noexcept {
    return current(r) && (r.bank==0 || r.bank==bank_size) && r.at>=r.bank && r.at-r.bank==r.offset &&
        r.offset<=bank_size-size && !(r.offset&15u) && r.offset<=stream.size() && stream.size()-r.offset>=size &&
        packed(stream.subspan(r.offset)) && !std::memcmp(stream.data()+r.offset,r.packet.data(),size);
}
// One attempt at the original bank transfer. Offset arithmetic only: never
// search the stream for a similar (or even byte-identical) sprite.
inline Receipt take(std::uint32_t address, std::span<const std::uint8_t> stream, bool normal) noexcept {
    if (!pending.receipt.invocation) return {};
    const auto p=std::exchange(pending,{});
    auto r=p.receipt;
    if (!normal || (r.bank!=0 && r.bank!=bank_size) || address!=(0x80000000u|r.bank) ||
        stream.size()>bank_size || !p.revisions.current() || r.at<r.bank || r.at-r.bank>bank_size-size) return {};
    r.offset=r.at-r.bank;
    return exact(r,stream)?r:Receipt{};
}

// Scope of exactly one accepted (unsplit) original packed run, on the GS
// render owner. No receipt survives a missing or rejected draw.
inline thread_local const Receipt *next_kick{};
class KickScope {
public:
    explicit KickScope(const Receipt &r) noexcept { next_kick=&r; }
    ~KickScope() { next_kick=nullptr; }
    KickScope(const KickScope&)=delete;
    KickScope& operator=(const KickScope&)=delete;
};
inline const Receipt *consume_kick() noexcept {
    const auto *r=std::exchange(next_kick,nullptr);
    return r && current(*r)?r:nullptr;
}
template<class State,class GSVertex>
inline const Receipt *neighbour(const State &s, const GSVertex *vertices, int count) noexcept {
    const auto *r=consume_kick();
    if (!r || count!=2 || s.prim!=0x176 || !(s.prmodecont&1u)) return nullptr;
    const auto &c=s.ctx[0];
    if (c.tex0!=word<std::uint64_t>(r->packet.data()+32) || c.xyoffset!=0x720000006c00ull ||
        c.scissor!=0x1bf0000027f0000ull || ((c.frame>>24)&63u)!=1u) return nullptr;
    const auto *rgba=r->packet.data()+16;
    for (unsigned i=0;i<2;++i) {
        const auto *uv=r->packet.data()+48+32*i,*xyz=uv+16;
        const auto &v=vertices[i];
        if (v.x!=word<std::uint32_t>(xyz) || v.y!=word<std::uint32_t>(xyz+4) ||
            v.z!=(word<std::uint32_t>(xyz+8)>>4) || v.u!=word<std::uint32_t>(uv) || v.v!=word<std::uint32_t>(uv+4) ||
            v.r!=word<std::uint32_t>(rgba) || v.g!=word<std::uint32_t>(rgba+4) || v.b!=word<std::uint32_t>(rgba+8) ||
            v.a!=word<std::uint32_t>(rgba+12) || v.q!=1.f || v.f!=((word<std::uint32_t>(xyz+12)>>4)&255u)) return nullptr;
    }
    return r;
}
}

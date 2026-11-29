#pragma once
#include "ps2/scratch_revision.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace ps2::gs::scene_fade {
inline constexpr unsigned qwords=4, bytes=qwords*16, bank_bytes=8192;
inline constexpr std::uint64_t tag=0x3023400000008001ull, regs=0xfffffffffffff551ull;
inline constexpr std::uint32_t prim=0x46, rgba=0x80000000u;
inline constexpr unsigned x0=27648,y0=29184,x1=37888,y1=36352;
struct Receipt { std::uint32_t at{}; };
static_assert(sizeof(Receipt)==4);

inline bool enabled() {
    static const bool selected=[] {
        const auto *v=std::getenv("AT1_NATIVE_FRAME_FADE_QA");
        return !v || std::string_view(v)=="1";
    }();
    return selected;
}
template<class T>
inline T read(const std::uint8_t *p) noexcept {
    T value;
    std::memcpy(&value,p,sizeof value);
    return value;
}
inline bool exact(std::span<const std::uint8_t> data) noexcept {
    if (data.size()<bytes || read<std::uint64_t>(data.data())!=tag ||
        read<std::uint64_t>(data.data()+8)!=regs) return false;
    const auto word=[&](unsigned i){return read<std::uint32_t>(data.data()+4*i);};
    const auto vertex=[&](unsigned i,unsigned x,unsigned y) {
        return (word(i)&0xffffu)==x && (word(i+1)&0xffffu)==y && !word(i+2) && !(word(i+3)&0x8000u);
    };
    return !(word(4)&255u) && !(word(5)&255u) && !(word(6)&255u) && (word(7)&255u)==128u &&
        vertex(8,x0,y0) && vertex(12,x1,y1);
}
inline bool contains(Receipt r,std::size_t begin,std::size_t size) noexcept {
    return !(r.at&15u) && r.at>=begin && r.at-begin<=size && bytes<=size-(r.at-begin);
}

struct Pending {
    unsigned at{};
    std::array<scratch_revision::LaneSnapshot,bytes/8> lanes{};
};
inline thread_local std::array<std::optional<Pending>,2> pending;

inline void authored(unsigned scratch,std::span<const std::uint8_t> packet) noexcept {
    if (scratch<0x70000000u || scratch>=0x70004000u || (scratch&15u) || !exact(packet)) return;
    const auto at=scratch-0x70000000u;
    if (at%bank_bytes>bank_bytes-bytes) return;
    Pending p{at};
    for (unsigned i=0;i<p.lanes.size();++i) p.lanes[i]=scratch_revision::snapshot64(at+8*i);
    pending[at/bank_bytes]=p;
}

// One terminal attempt at the actual bank DMA. Never search for equal tags.
inline std::optional<Receipt> take(std::uint32_t address,std::span<const std::uint8_t> stream,bool normal) noexcept {
    if (address!=0x80000000u && address!=0x80002000u) return {};
    const auto bank=address&bank_bytes;
    const auto p=std::exchange(pending[bank/bank_bytes],std::nullopt);
    if (!p || !normal || stream.size()>bank_bytes) return {};
    for (const auto &lane:p->lanes) if (!scratch_revision::matches64(lane)) return {};
    const Receipt r{p->at-bank};
    return contains(r,0,stream.size()) && exact(stream.subspan(r.at)) ? std::optional(r) : std::nullopt;
}
bool render();
}

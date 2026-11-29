#pragma once
#include "at1_native_packets.hpp"
#include "ps2/memory.hpp"
#include <bitset>
#include <variant>

namespace at1::deferred_enter {
struct Rect {int x0,y0,x1,y1; bool operator==(const Rect &) const = default;};
struct Geometry {
    int x,y,w,h;
    unsigned depth,opacity;
    std::vector<Rect> spans;
    unsigned qwc() const { return 1+2*unsigned(spans.size()); }
    void write(std::uint8_t *dst) const noexcept {
        const auto append=[&](const auto &words) {
            std::memcpy(dst,words.data(),sizeof words);dst+=sizeof words;
        };
        const auto xyz=[&](int tx,int ty) {
            return std::uint64_t(std::uint16_t(tx)) | (std::uint64_t(std::uint16_t(ty))<<16) |
                   (std::uint64_t(depth)<<32);
        };
        append(std::array<std::uint64_t,2>{spans.size() | (1ull<<15) | (1ull<<58) | (4ull<<60),0x5510});
        for(const auto &r:spans)
            append(std::array<std::uint64_t,4>{0x146,0xffffffull|(std::uint64_t(opacity)<<24),
                xyz(x+r.x0*w/20,y+r.y0*h/22),xyz(x+r.x1*w/20,y+r.y1*h/22)});
    }
};
// Compact source-authored coverage shared by all compatible 20-by-22 prompts.
struct Draw {
    int x,y;
    native_ui::SpriteTail tail;
    std::array<std::uint32_t,22> rows;
};
static_assert(sizeof(Draw)==124 && std::is_trivially_copyable_v<Draw>);
template<class F> void visit(const Draw &d,F &&use) {
    for (unsigned y=0;y<d.rows.size();++y) {
        auto row=d.rows[y];
        while (row) {
            const unsigned x=std::countr_zero(row);
            const unsigned n=std::countr_one(row>>x);
            row &= ~(((1u<<n)-1u)<<x);
            use(Rect{int(x),int(y),int(x+n),int(y+1)});
        }
    }
}
inline int fixed_base(int p,unsigned tail) { return p*16-int((16u-(tail&15u))&15u); }
inline bool valid(const Draw &d) {
    if (d.x<0 || d.y<0 || d.x>2048-20 || d.y>2048-22 ||
        !d.tail.spans || d.tail.spans>220 || !d.tail.opacity || d.tail.opacity>128 ||
        !std::ranges::all_of(d.rows,[](unsigned row){return row < (1u<<20);})) return false;
    const auto x=fixed_base(d.x,d.tail.x0), y=fixed_base(d.y,d.tail.y0);
    if (x<0 || y<0) return false;
    unsigned count=0;
    Rect last{};
    visit(d,[&](Rect r){++count; last=r;});
    return count==d.tail.spans && d.tail.x0==unsigned(x+16*last.x0) &&
        d.tail.y0==unsigned(y+16*last.y0) && d.tail.x1==unsigned(x+16*last.x1) &&
        d.tail.y1==unsigned(y+16*last.y1);
}
inline std::optional<Draw> draw(const Geometry &g) {
    constexpr int ox=1728*16,oy=1824*16;
    if (g.spans.empty() || g.spans.size()>220 || g.w!=320 || g.h!=352 || g.x<ox || g.y<oy) return std::nullopt;
    const auto ceil16=[](int n){return (n+15)/16;};
    const auto X=g.x-ox,Y=g.y-oy;
    const auto &last=g.spans.back();
    Draw d{ceil16(X),ceil16(Y),{unsigned(X+last.x0*16),unsigned(Y+last.y0*16),
        unsigned(X+last.x1*16),unsigned(Y+last.y1*16),g.depth,unsigned(g.spans.size()),g.opacity},{}};
    for (const auto &r:g.spans) {
        if (r.x0<0 || r.x1>20 || r.x0>=r.x1 || r.y0<0 || r.y1>22 || r.y1!=r.y0+1)
            return std::nullopt;
        const auto mask=((1u<<(r.x1-r.x0))-1)<<r.x0;
        for (int y=r.y0;y<r.y1;++y) d.rows[y]|=mask;
    }
    if (!valid(d)) return std::nullopt;
    unsigned span=0;
    bool exact=true;
    visit(d,[&](Rect r){exact &= g.spans[span++]==r;});
    return exact ? std::optional{d} : std::nullopt;
}
// These are the exact EE values, including bits ignored by the renderer.
struct HseSource {
    std::array<std::uint32_t,4> color{};
    std::array<std::uint32_t,2> x{},y{},u{},v{};
    std::uint32_t depth{},fog{};
    hse_sprite::Sprite sprite() const {
        hse_sprite::Sprite draw;
        for(unsigned i=0;i<color.size();++i) draw.rgba|=(color[i]&255u)<<(8*i);
        for(unsigned i=0;i<x.size();++i)
            draw.endpoints[i]={std::uint16_t(x[i]),std::uint16_t(y[i]),std::uint16_t(u[i]&0x3fffu),
                              std::uint16_t(v[i]&0x3fffu),0xffffffu,255};
        return draw;
    }
    void write(std::uint8_t *dst) const noexcept {
        const auto set=[&](unsigned at,const auto &value){std::memcpy(dst+at,&value,sizeof value);};
        set(0,hse_sprite::tag);set(8,hse_sprite::regs);set(16,hse_sprite::tex0);
        set(32,color);
        for(unsigned i=0;i<x.size();++i) {
            set(48+32*i,u[i]);set(52+32*i,v[i]);set(64+32*i,x[i]);set(68+32*i,y[i]);
            set(72+32*i,depth);set(76+32*i,fog);
        }
    }
};
struct EnterSource { Geometry geometry; Draw draw; };
using DrawEvent=std::variant<Draw,hse_sprite::Sprite>;
struct Lease : ps2::scratch_revision::DeferredRange<(1+2*220)*16> {
    using Source=std::variant<EnterSource,HseSource>;
    Source source;
    Lease(unsigned at,Source operation)
      : DeferredRange(at,std::holds_alternative<EnterSource>(operation) ?
            std::get<EnterSource>(operation).geometry.qwc()*16 : hse_sprite::bytes),
        source(std::move(operation)) {}
    DrawEvent draw() const {
        if (const auto *enter=std::get_if<EnterSource>(&source)) return enter->draw;
        return std::get<HseSource>(source).sprite();
    }
    void write(std::uint8_t *raw) const noexcept {
        if (const auto *enter=std::get_if<EnterSource>(&source)) enter->geometry.write(raw);
        else std::get<HseSource>(source).write(raw);
    }
};
inline constexpr unsigned bank_bytes=native_packets::kBankBytes;
using Ranges=ps2::scratch_revision::DeferredRanges<Lease,bank_bytes,2>;
inline Ranges ranges; // EE owner; only value-owned draw records cross DMA.
inline auto &banks=ranges.banks;
inline std::uint64_t hse_authored{}, hse_published{}, hse_materialized{};
inline void copied(const Lease &lease,unsigned bytes) noexcept {
    if (std::holds_alternative<HseSource>(lease.source)) hse_materialized+=bytes;
}
inline void before_access(unsigned offset,std::size_t bytes) noexcept {
    ranges.read(ps2::g_spr,offset,bytes,copied);
}
inline void before_overwrite(unsigned offset,std::size_t bytes) noexcept {
    ranges.overwrite(offset,bytes);
}
inline void invalidate_splices() noexcept { ranges.invalidate(); }
inline bool install_owner() noexcept {
    static const ps2::scratch_revision::AccessOwner hooks{ps2::g_spr,before_access,before_overwrite};
    auto &owner=ps2::scratch_revision::access_owner;
    const auto *expected=owner.load(std::memory_order_acquire);
    if(expected!=&hooks &&
       (expected || !owner.compare_exchange_strong(expected,&hooks,std::memory_order_acq_rel)))return false;
    return true;
}

inline Lease *reserve_source(Lease lease) noexcept {
    if (!install_owner()) return nullptr;
    if (std::holds_alternative<HseSource>(lease.source)) {
        // These three lanes are not written by the source operation.
        for (const auto offset:std::array{24u,56u,88u})
            for (unsigned i=offset;i<offset+8;++i) lease.physical.set(i);
    }
    return ranges.reserve(ps2::g_spr,std::move(lease),copied);
}

inline bool reserve(unsigned offset,Geometry geometry) {
    const auto authored=draw(geometry);
    return authored && reserve_source({offset,EnterSource{std::move(geometry),*authored}});
}
inline HseSource *reserve_hse(unsigned offset) noexcept {
    if (auto *lease=reserve_source({offset,HseSource{}})) {
        ++hse_authored;
        return std::get_if<HseSource>(&lease->source);
    }
    return nullptr;
}
// A partial, overwritten, revoked, or prior-epoch interval is a real read.
// The caller materializes it before interpreting any GIF bytes.
using CompleteBank=Ranges::Complete;
inline CompleteBank complete_bank(std::uint32_t address,std::size_t bytes) {
    if (!(address&0x80000000u)) return {};
    return ranges.complete(address&(ps2::kScratchpadSize-1),bytes);
}
struct Operation {
    unsigned offset{},bytes{};
    DrawEvent draw;
};
} // namespace at1::deferred_enter

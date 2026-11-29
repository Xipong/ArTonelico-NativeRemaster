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
// Compact native ink for the single authenticated 20-by-22 Enter raster.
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
        d.tail.spans!=45 || !d.tail.opacity || d.tail.opacity>128 ||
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
    if (g.spans.size()!=45 || g.w!=320 || g.h!=352 || g.x<ox || g.y<oy) return std::nullopt;
    const auto ceil16=[](int n){return (n+15)/16;};
    const auto X=g.x-ox,Y=g.y-oy;
    const auto &last=g.spans.back();
    Draw d{ceil16(X),ceil16(Y),{unsigned(X+last.x0*16),unsigned(Y+last.y0*16),
        unsigned(X+last.x1*16),unsigned(Y+last.y1*16),g.depth,45,g.opacity},{}};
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
struct Lease {
    static constexpr unsigned max_bytes=91*16;
    unsigned offset;
    std::variant<EnterSource,HseSource> source;
    std::bitset<max_bytes> physical{};
    bool detached=false, overwritten=false;
    unsigned bytes() const { return std::holds_alternative<EnterSource>(source) ? max_bytes : hse_sprite::bytes; }
    unsigned end() const { return offset+bytes(); }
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
using Bank=std::array<std::optional<Lease>,2>;
inline std::array<Bank,2> banks; // EE owner, never queued by reference
inline std::uint64_t hse_authored{}, hse_published{}, hse_materialized{};

template<class F> void intersect(unsigned offset,std::size_t bytes,F &&apply) noexcept {
    constexpr auto size=ps2::kScratchpadSize;
    if(!bytes)return;
    offset%=size;
    auto range=[&](unsigned begin,unsigned end) {
        for (auto &bank:banks) for (auto &entry:bank) if (entry && begin<entry->end() && entry->offset<end)
            apply(entry,std::max(begin,entry->offset)-entry->offset,std::min(end,entry->end())-entry->offset);
    };
    if(bytes>=size) {range(0,size);return;}
    const auto first=unsigned(std::min<std::size_t>(bytes,size-offset));
    range(offset,offset+first);
    if (bytes>first) range(0,unsigned(bytes-first));
}
inline void before_access(unsigned offset,std::size_t bytes) noexcept {
    intersect(offset,bytes,[](auto &entry,unsigned begin,unsigned end) {
        auto &lease=*entry;
        unsigned first=begin;
        while(first<end && lease.physical[first]) ++first;
        if(first==end) return;
        std::array<std::uint8_t,Lease::max_bytes> raw;
        lease.write(raw.data());
        unsigned written=0;
        for (auto i=first;i<end;++i) if (!lease.physical[i]) {
            ps2::g_spr[lease.offset+i]=raw[i];
            lease.physical.set(i);
            ++written;
        }
        if (std::holds_alternative<HseSource>(lease.source)) hse_materialized+=written;
        // A physical copy does not revise the logically authored SPR bytes.
    });
}
inline void before_overwrite(unsigned offset,std::size_t bytes) noexcept {
    intersect(offset,bytes,[](auto &entry,unsigned begin,unsigned end) {
        entry->overwritten=true;
        for (auto i=begin;i<end;++i) entry->physical.set(i);
        if (entry->physical.all()) entry.reset();
    });
}
inline void invalidate_splices() noexcept {
    for (auto &bank:banks) for (auto &entry:bank) if (entry) entry->detached=true;
}
inline bool install_owner() noexcept {
    static const ps2::scratch_revision::AccessOwner hooks{ps2::g_spr,before_access,before_overwrite};
    auto &owner=ps2::scratch_revision::access_owner;
    const auto *expected=owner.load(std::memory_order_acquire);
    if(expected!=&hooks &&
       (expected || !owner.compare_exchange_strong(expected,&hooks,std::memory_order_acq_rel)))return false;
    return true;
}

inline Lease *reserve_source(Lease lease) noexcept {
    if(lease.offset>=ps2::kScratchpadSize || (lease.offset&15u) ||
       lease.bytes()>bank_bytes-lease.offset%bank_bytes) return nullptr;
    auto &bank=banks[lease.offset/bank_bytes];
    auto slot=bank.end();
    for (auto it=bank.begin();it!=bank.end();++it) {
        if (!*it) {
            if (slot==bank.end()) slot=it;
            continue;
        }
        const auto &old=**it;
        if (old.detached && old.offset==lease.offset && old.bytes()==lease.bytes()) {
            slot=it;
        } else if (std::holds_alternative<EnterSource>(old.source) ||
                   std::holds_alternative<EnterSource>(lease.source) ||
                   (old.offset<lease.end() && lease.offset<old.end())) {
            return nullptr;
        }
    }
    if (slot==bank.end() || !install_owner()) return nullptr;
    const auto offset=lease.offset;
    if (std::holds_alternative<HseSource>(lease.source)) {
        // EE never wrote these three 64-bit lanes. They keep their old values
        // and provenance, along with physical bits outside the logical span.
        lease.physical.set();
        for (const auto &r:std::array<std::pair<unsigned,unsigned>,4>{{{0,24},{32,24},{64,24},{96,16}}}) {
            for (unsigned i=r.first;i<r.first+r.second;++i) lease.physical.reset(i);
            ps2::scratch_revision::physical_write(offset+r.first,r.second);
        }
    } else {
        ps2::scratch_revision::physical_write(offset,lease.bytes());
    }
    return &slot->emplace(std::move(lease));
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
// A bank may read past an old or partially overwritten lease. Such a
// read must use the logical scratch bytes before interpreting its GIF tags.
struct CompleteBank {
    std::array<Lease *,2> leases{};
    unsigned count{};
    explicit operator bool() const { return count!=0; }
    auto spans() const { return std::span(leases).first(count); }
};
inline CompleteBank complete_bank(std::uint32_t address,std::size_t bytes) {
    if((address!=0x80000000u && address!=0x80002000u) || !bytes || bytes>bank_bytes || (bytes&15u))return {};
    const auto offset=address&(ps2::kScratchpadSize-1);
    CompleteBank found;
    for (auto &entry:banks[offset/bank_bytes]) if (entry && entry->offset<offset+bytes) {
        if (entry->detached || entry->overwritten || entry->end()>offset+bytes) return {};
        found.leases[found.count++]=&*entry;
    }
    if (found.count==2 && found.leases[0]->offset>found.leases[1]->offset)
        std::swap(found.leases[0],found.leases[1]);
    return found;
}
} // namespace at1::deferred_enter

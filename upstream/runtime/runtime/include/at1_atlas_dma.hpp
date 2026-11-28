#pragma once
// Value-owned metadata for the original Qmap PACKED quad. No guest memory
// crosses the DMA boundary; unsupported streams still deliver original bytes.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include "ps2/scratch_revision.hpp"
#include "at1_scene_source.hpp"

namespace ps2::gs { struct State; struct Vertex; }

namespace ps2::atlas_dma {
inline constexpr unsigned quad_words=11, quad_bytes=quad_words*16, rect_words=7, rect_bytes=rect_words*16, capacity=48, bank_bytes=8192;
inline constexpr std::uint32_t ram_bytes=32u<<20;
struct Cell { std::uint16_t left,top,right,bottom; };
// Bound once by the GPU owner before normal execution. Without that consumer
// the writer does not stage a claim and the original GS path remains intact.
using Consumer = void (*)(const gs::State &,const gs::Vertex *,int,Cell);
inline Consumer consumer;
inline constexpr std::uint64_t quad_namespace=0x51ull<<56;
inline constexpr std::uint64_t quad_bit=1ull<<55; // disjoint from type-50 sprite parts
struct Motion { std::uint64_t part{}, lifetime{}; };
// Projected compatibility operands, not the source of native world geometry.
// Keep ADC separate: all 32 bits of depth_fog are meaningful to the GS.
struct QuadVertex {
    std::uint16_t x, y, u, v;
    std::uint32_t depth_fog;
    unsigned z() const noexcept {return depth_fog&0xffffffu;}
    unsigned fog() const noexcept {return depth_fog>>24;}
};
struct TypedQuad {
    static constexpr unsigned present=16, adc_mask=15, source_chart=32;
    std::array<QuadVertex,4> vertices{};
    scene_source::Matrix chart{};
    unsigned flags{};
    explicit operator bool() const noexcept {return flags&present;}
    bool adc(unsigned i) const noexcept {return flags&(1u<<i);}
};
struct Proof {
    Cell cell{};
    std::uint32_t apron{};
    float rectangle_scale{}; // fills the prior alignment gap for Motion
    Motion motion{};
    scene_source::Qmap source{};
    TypedQuad quad{};
};
struct Claim { std::uint32_t offset; Proof proof; };
inline bool rectangle(const Proof &p) noexcept {
    return p.source.kind==scene_source::qmap_rectangle;
}
inline unsigned packet_size(const Proof &p) noexcept {return rectangle(p)?rect_bytes:quad_bytes;}
inline std::uint64_t rect_tag(unsigned ctx) noexcept {return 0x60bb400000008001ull|(std::uint64_t(ctx)<<56);}
inline std::uint64_t rect_regs(unsigned ctx) noexcept {return 0xffffffffff434361ull+std::uint64_t(ctx)*16;}

// Claims describe actual emitted GIF quads. The source bytes are borrowed
// only during the DMA/queue consumer call. Posting takes the first owned copy
// and must complete before the guest DMA bank or previous queue item is reused.
// Apron and motion proofs share transport, but neither authorizes the other.
struct Message {
    std::uint64_t epoch;
    std::uint32_t qwc, count;
    std::array<Claim,capacity> claims;
    std::span<const std::uint8_t> stream;
};
struct WireHeader {
    std::uint64_t epoch;
    std::uint32_t count, reserved;
};
static_assert(sizeof(WireHeader)==16 && sizeof(QuadVertex)==12 && sizeof(Proof)==520 &&
              std::is_trivially_copyable_v<Claim>);
inline std::atomic<std::uint64_t> epoch{1};
inline bool current(std::uint64_t id) noexcept { return id && id==epoch.load(std::memory_order_relaxed); }
inline void reset_epoch() noexcept {
    auto id=epoch.load(std::memory_order_relaxed);
    while(id && !epoch.compare_exchange_weak(id,id==UINT64_MAX?0:id+1,std::memory_order_relaxed)) {}
}

// EE-only revisions for the live type-50 Qmap slot, not the transient
// packet/bank. A slot rebinding (even to identical values) starts a new
// incarnation. Descriptor/row/chart rewrites are source rebinding as well;
// ordinary animation modifies the separately owned data record.
namespace sprite_lifetimes {
struct Owner {
    std::uint32_t slot, descriptor, row, data, chart;
    bool operator==(const Owner &) const = default;
};
struct Lease { Owner owner{}; std::uint32_t birth{}; };

struct Range {
    std::uint32_t lo=ram_bytes, hi{};
    bool intersects(std::uint32_t begin,std::uint64_t end) const noexcept {
        return begin<end && begin<hi && end>lo;
    }
    void add(unsigned start,unsigned size) noexcept {lo=std::min(lo,start);hi=std::max(hi,start+size);}
};
inline bool binding_written(Owner o,std::uint32_t begin,std::uint64_t end) noexcept {
    const auto overlaps=[&](unsigned at,unsigned size){return begin<at+size && end>at;};
    return overlaps(o.slot,4) || overlaps(o.slot+32,1) || overlaps(o.slot+36,4) ||
           overlaps(o.descriptor,16) || overlaps(o.row,20) || overlaps(o.chart,4);
}

// Most stores inside the union envelopes update pose/anchor bytes, not a
// binding. Index the existing lease slots by small memory chunks so those
// stores do not walk the whole roster. Hash collisions only add candidates;
// binding_written remains the exact byte-range test. One bit belongs to one
// lease slot, so replacing it removes all of that slot's old addresses.
template<std::size_t Capacity>
struct BindingWrites {
    static_assert(Capacity%64==0);
    static constexpr unsigned chunk_shift=9,bucket_count=256;
    using Mask=std::array<std::uint64_t,Capacity/64>;
    std::array<Mask,bucket_count> buckets{};
    template<class Visit>
    static void addresses(Owner o,Visit visit) noexcept {
        const auto span=[&](unsigned at,unsigned bytes) {
            const auto end=at+bytes;
            if(end<=at)return;
            for(auto chunk=at>>chunk_shift;chunk<=((end-1)>>chunk_shift);++chunk)
                visit(chunk&(bucket_count-1));
        };
        span(o.slot,4);span(o.slot+32,1);span(o.slot+36,4);
        span(o.descriptor,16);span(o.row,20);span(o.chart,4);
    }
    void replace(unsigned index,Owner before,Owner after) noexcept {
        // Invalidation retires birth, not the indexed addresses. Rebinding
        // that same nonempty slot needs no bucket writes.
        if(before.slot && before==after)return;
        const auto word=index/64;
        const auto bit=std::uint64_t(1)<<(index%64);
        addresses(before,[&](unsigned bucket){buckets[bucket][word]&=~bit;});
        addresses(after,[&](unsigned bucket){buckets[bucket][word]|=bit;});
    }
    void written(std::array<Lease,Capacity> &leases,std::uint32_t begin,std::uint64_t end) const noexcept {
        if(begin>=end)return;
        const auto first=std::uint64_t(begin)>>chunk_shift,last=(end-1)>>chunk_shift;
        if(last-first>=bucket_count-1) {
            for(auto &lease:leases)
                if(lease.birth && binding_written(lease.owner,begin,end))lease.birth=0;
            return;
        }
        auto candidates=buckets[first&(bucket_count-1)];
        for(auto chunk=first+1;chunk<=last;++chunk) {
            const auto &more=buckets[chunk&(bucket_count-1)];
            for(unsigned i=0;i<candidates.size();++i)candidates[i]|=more[i];
        }
        for(unsigned word=0;word<candidates.size();++word)
            for(auto bits=candidates[word];bits;bits&=bits-1) {
                auto &lease=leases[64*word+std::countr_zero(bits)];
                if(lease.birth && binding_written(lease.owner,begin,end))lease.birth=0;
            }
    }
};

// An index is only a hint. Never skip the real owner's birth/identity
// check, and keep its original eviction and first-free order on misses.
template<std::size_t Capacity>
struct SlotHint {
    static_assert((Capacity & (Capacity-1))==0 && Capacity<UINT16_MAX);
    std::array<std::uint16_t,Capacity*2> indices{};
    static unsigned bucket(std::uint32_t slot) noexcept {
        return ((slot>>4)^(slot>>16)) & (Capacity*2-1);
    }
    const Lease *find(const std::array<Lease,Capacity> &leases,Owner owner) const noexcept {
        const auto index=indices[bucket(owner.slot)];
        if (!index) return nullptr;
        const auto &lease=leases[index-1];
        return lease.birth && lease.owner==owner ? &lease : nullptr;
    }
    std::uint64_t remember(const std::array<Lease,Capacity> &leases,const Lease &lease,std::uint64_t id) noexcept {
        indices[bucket(lease.owner.slot)]=static_cast<std::uint16_t>(&lease-leases.data()+1);
        return (id<<32)|lease.birth;
    }
};
inline std::array<Lease,128> leases{};
inline SlotHint<leases.size()> hint{};
inline BindingWrites<leases.size()> writes{};
inline unsigned next{};
inline std::uint32_t serial{};
inline Range slots, descriptors, rows, charts;
inline std::uint64_t producer_epoch{};
inline void written(std::uint32_t begin,std::uint64_t end) noexcept {
    if(!producer_epoch || (!slots.intersects(begin,end) && !descriptors.intersects(begin,end) &&
       !rows.intersects(begin,end) && !charts.intersects(begin,end)))return;
    writes.written(leases,begin,end);
}
inline std::uint64_t bind(Owner owner) noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if (!id || id>UINT32_MAX) return 0;
    if (producer_epoch!=id) {
        producer_epoch=id; leases={}; writes={}; next=serial=0; slots=descriptors=rows=charts={};
    }
    if (const auto *lease=hint.find(leases,owner)) return (id<<32)|lease->birth;
    Lease *free=nullptr;
    for(auto &lease:leases) {
        if(lease.birth && lease.owner==owner) return hint.remember(leases,lease,id);
        if(lease.owner.slot==owner.slot) lease.birth=0;
        if(!free && !lease.birth) free=&lease;
    }
    if(serial==UINT32_MAX)return 0;
    auto &lease=free ? *free : leases[next++%leases.size()];
    writes.replace(unsigned(&lease-leases.data()),lease.owner,owner);
    lease={owner,++serial};
    slots.add(owner.slot,40);descriptors.add(owner.descriptor,16);
    rows.add(owner.row,20);charts.add(owner.chart,4);
    return hint.remember(leases,lease,id);
}
} // namespace sprite_lifetimes

// The original Qmap list slot owns each placement. The descriptor and
// resource row are authored bindings; the flattened data carries pose.
namespace quad_lifetimes {
using Owner=sprite_lifetimes::Owner;
using Lease=sprite_lifetimes::Lease;
using sprite_lifetimes::SlotHint;
using sprite_lifetimes::BindingWrites;
using sprite_lifetimes::Range;
using sprite_lifetimes::binding_written;
inline std::atomic<bool> enabled{false};
inline std::array<Lease,512> leases{};
inline SlotHint<leases.size()> hint{};
inline BindingWrites<leases.size()> writes{};
inline unsigned next{};
inline std::uint32_t serial{};
inline std::uint64_t producer_epoch{};
inline Range slots, descriptors, rows, charts;
inline void written(std::uint32_t begin,std::uint64_t end) noexcept {
    if(!producer_epoch || (!slots.intersects(begin,end) && !descriptors.intersects(begin,end) &&
       !rows.intersects(begin,end) && !charts.intersects(begin,end)))return;
    writes.written(leases,begin,end);
}
inline std::uint64_t bind(Owner owner) noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if(!id || id>UINT32_MAX)return 0;
    if(producer_epoch!=id) {
        producer_epoch=id;leases={};writes={};next=serial=0;slots=descriptors=rows=charts={};
    }
    if (const auto *lease=hint.find(leases,owner)) return (id<<32)|lease->birth;
    Lease *free=nullptr;
    for(auto &lease:leases) {
        if(lease.birth && lease.owner.slot==owner.slot) {
            if(lease.owner==owner)return hint.remember(leases,lease,id);
            free=&lease;
            break;
        }
        if(!lease.birth && !free)free=&lease;
    }
    if(serial==UINT32_MAX)return 0;
    auto &lease=free ? *free : leases[next++%leases.size()];
    writes.replace(unsigned(&lease-leases.data()),lease.owner,owner);
    lease={owner,++serial};
    slots.add(owner.slot,40);descriptors.add(owner.descriptor,16);
    rows.add(owner.row,20);charts.add(owner.chart,4);
    return hint.remember(leases,lease,id);
}
} // namespace quad_lifetimes

template<class T> inline T word(const std::uint8_t *p) noexcept {
    T result;
    std::memcpy(&result,p,sizeof result);
    return result;
}
inline unsigned context(const std::uint8_t *tag) noexcept { return (word<std::uint64_t>(tag)>>56)&1u; }
inline std::uint64_t quad_tag(unsigned ctx) noexcept {return 0xa0ba400000008001ull|(std::uint64_t(ctx)<<56);}
inline std::uint64_t quad_regs(unsigned ctx) noexcept {return 0xffffff4343434361ull+std::uint64_t(ctx)*16;}
inline bool quad_header(const std::uint8_t *p,unsigned ctx) noexcept {
    return word<std::uint64_t>(p)==quad_tag(ctx) && word<std::uint64_t>(p+8)==quad_regs(ctx);
}
inline bool quad(std::span<const std::uint8_t,quad_bytes> packet,Cell cell) noexcept {
    const auto *p=packet.data();
    const unsigned ctx=context(p);
    if(!quad_header(p,ctx) ||
       cell.left>cell.right || cell.top>cell.bottom || cell.right>1022 || cell.bottom>1022) return false;
    const auto tex0=word<std::uint64_t>(p+32);
    const unsigned tw=(tex0>>26)&15u,th=(tex0>>30)&15u;
    if(((tex0>>20)&63u)!=0x13u || tw>10 || th>10 || cell.right>=(1u<<tw) || cell.bottom>=(1u<<th))return false;
    for(unsigned i=0;i<4;++i) {
        const auto *uv=p+(3+2*i)*16;
        if(word<std::uint32_t>(uv)!=16u*((i&1)?cell.right+1u:cell.left) ||
           word<std::uint32_t>(uv+4)!=16u*((i&2)?cell.bottom+1u:cell.top)) return false;
    }
    return true;
}
inline bool valid_proof(std::span<const std::uint8_t> packet,const Proof &p) noexcept {
    const auto id=p.motion.lifetime;
    const auto part=p.motion.part;
    if(packet.size()!=packet_size(p) || !scene_source::valid(p.source) ||
       (p.source.version && !part))return false;
    if(p.quad.flags && (!p.quad || (p.quad.flags&~(TypedQuad::present|TypedQuad::adc_mask|TypedQuad::source_chart)) ||
       ((p.quad.flags&TypedQuad::source_chart) && !scene_source::finite(p.quad.chart)) ||
       p.source.version!=scene_source::qmap_version || p.source.kind!=scene_source::qmap_quad ||
       std::any_of(p.quad.vertices.begin(),p.quad.vertices.end(),[](const QuadVertex &v) {
           return (v.u|v.v)>0x3fffu;
       })))return false;
    const auto ctx=context(packet.data());
    if(rectangle(p)) {
        return p.source.version==scene_source::qmap_version && !p.apron && p.rectangle_scale>0.f &&
            p.rectangle_scale<=1.f && (part&0xffc0000000000000ull)==quad_namespace &&
            (id>>32) && (id&UINT32_MAX) &&
            word<std::uint64_t>(packet.data())==rect_tag(ctx) &&
            word<std::uint64_t>(packet.data()+8)==rect_regs(ctx);
    }
    if(p.apron>1 || (!p.apron && !part) ||
       (p.apron && !quad(std::span<const std::uint8_t,quad_bytes>(packet.data(),quad_bytes),p.cell)))return false;
    if(!part)return !id;
    return (part&0xffc0000000000000ull)==(quad_namespace|quad_bit) &&
           (id>>32) && (id&UINT32_MAX) && quad_header(packet.data(),ctx);
}
template<class ReadClaim>
inline bool valid_claim_records(std::span<const std::uint8_t> stream, unsigned count, ReadClaim read) noexcept {
    if(stream.size()<rect_bytes || !count || count>capacity) return false;
    unsigned end=0;
    for(unsigned i=0;i<count;++i) {
        const auto &c=read(i);
        const auto bytes=packet_size(c.proof);
        if((c.offset&15) || c.offset<end || c.offset>stream.size() || bytes>stream.size()-c.offset ||
           !valid_proof(stream.subspan(c.offset,bytes),c.proof))return false;
        end=c.offset+bytes;
    }
    return true;
}
inline bool valid_stream(const Message &m) noexcept {
    return m.qwc && m.qwc<=bank_bytes/16 && m.stream.size()==std::size_t(m.qwc)*16;
}
inline bool valid(const Message &m) noexcept {
    if(!valid_stream(m)) return false;
    return valid_claim_records(m.stream,m.count,
        [&](unsigned i) -> const Claim & { return m.claims[i]; });
}

// The original stream is the first bounded prefix of every queue item. Even
// malformed/stale metadata can fall back to its unchanged GIF bytes once.
inline std::span<const std::uint8_t> original_bytes(unsigned qwc,std::span<const std::uint8_t> wire) noexcept {
    if(!qwc || qwc>bank_bytes/16 || wire.size()<qwc*16)return {};
    return wire.first(qwc*16);
}
struct WireView {
    WireHeader header{};
    std::span<const std::uint8_t> stream, records;
};
// Borrow from the queue item only for the duration of its consumer. The next
// queue still takes an owned copy; this view never survives either queue call.
inline WireView view_wire(unsigned qwc,std::span<const std::uint8_t> wire) noexcept {
    const auto original=original_bytes(qwc,wire);
    if(original.empty() || wire.size()>UINT32_MAX)return {};
    const auto suffix=wire.subspan(original.size());
    if(suffix.size()<sizeof(WireHeader))return {};
    const auto header=word<WireHeader>(suffix.data());
    if(header.reserved || !header.count || header.count>capacity)return {};
    const auto records=suffix.subspan(sizeof header);
    const auto bytes=std::size_t(header.count)*sizeof(Claim);
    if(records.size()!=bytes)return {};
    return {header,original,records};
}
inline bool decode(unsigned qwc,std::span<const std::uint8_t> wire,Message &m) noexcept {
    const auto view=view_wire(qwc,wire);
    if(!current(view.header.epoch))return false;
    const auto &header=view.header;
    // The queue suffix can be unaligned. Copy once into the final aligned
    // records, then validate those values without another per-claim copy.
    std::memcpy(m.claims.data(),view.records.data(),view.records.size());
    if(!valid_claim_records(view.stream,header.count,[&](unsigned i) -> const Claim & {
        return m.claims[i];
    }))return false;
    m.epoch=header.epoch;m.qwc=qwc;m.count=header.count;
    m.stream=view.stream;
    return true;
}

// EE thread only. Observe physical RAM writes after reservation, even if they
// restore the same bytes. Two display banks may be alive before DMA. The cheap
// union-envelope test avoids traversing pending records for ordinary stores.
struct Pending { std::uint32_t at, length; Proof proof; std::array<std::uint8_t,quad_bytes> packet; };
inline std::array<Pending,capacity*2> pending;
inline unsigned used;
inline std::uint32_t low=ram_bytes,high;
inline std::uint64_t producer_epoch;
inline void rebind() noexcept {
    low=ram_bytes;high=0;
    for(unsigned i=0;i<used;++i) {
        const auto &p=pending[i];
        const auto end=p.at+p.length;
        if(p.at<low)low=p.at;
        if(end>high)high=end;
    }
}
inline void clear() noexcept { used=0; low=ram_bytes; high=0; }
inline bool overlaps(std::uint64_t lo,std::uint64_t hi,const Pending &p) noexcept {return lo<p.at+p.length && p.at<hi;}
inline void written(std::uint32_t address,unsigned size) noexcept {
    const auto at=address&0x1fffffffu;
    const auto end=std::uint64_t(at)+size;
    if(!size)return;
    sprite_lifetimes::written(at,end);
    quad_lifetimes::written(at,end);
    if(at>=high || end<=low)return;
    unsigned keep=0;
    for(unsigned i=0;i<used;++i)if(!overlaps(at,end,pending[i])) {
        if(keep!=i)pending[keep]=pending[i];
        ++keep;
    }
    if(keep!=used){used=keep;rebind();}
}
inline bool stage(std::uint32_t at,std::span<const std::uint8_t> bytes,const Proof &proof) noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if(id!=producer_epoch){clear();producer_epoch=id;}
    const auto length=packet_size(proof);
    if(!id || !at || (at&15) || at>ram_bytes-length || used==pending.size() || !valid_proof(bytes,proof))return false;
    auto &out=pending[used++];out.at=at;out.length=length;out.proof=proof;
    std::memcpy(out.packet.data(),bytes.data(),length);
    if(at<low)low=at;
    if(at+length>high)high=at+length;
    return true;
}
inline bool seal(std::uint32_t address,std::span<const std::uint8_t> bytes,bool normal,Message &out) noexcept {
    const auto at=address&0x1fffffffu;
    if(!current(producer_epoch)){clear();return false;}
    // Do not let a scratch transfer retire a disjoint RAM owner. Partial and
    // unsupported RAM transfers DO retire their overlapped claims.
    if((address&0x80000000u) || at>=high || std::uint64_t(at)+bytes.size()<=low)return false;
    const bool admissible=normal && !(at&15) && bytes.size()>=rect_bytes && bytes.size()<=bank_bytes &&
                          !(bytes.size()&15) && at<ram_bytes && bytes.size()<=ram_bytes-at;
    unsigned count=0,keep=0;
    for(unsigned i=0;i<used;++i) {
        const auto &p=pending[i];
        if(!overlaps(at,std::uint64_t(at)+bytes.size(),p)) {
            if(keep!=i)pending[keep]=p;
            ++keep;
            continue;
        }
        const auto length=p.length;
        if(!admissible || p.at<at || p.at-at>bytes.size() || length>bytes.size()-(p.at-at) ||
           std::memcmp(p.packet.data(),bytes.data()+p.at-at,length))continue;
        if(count<capacity)out.claims[count++]={p.at-at,p.proof};
    }
    used=keep;rebind();
    if(!count)return false;
    // The writer normally appends in order even across bank flips. Stable
    // sort here rather than requiring chronological addresses across callers.
    for(unsigned i=1;i<count;++i) {
        if(out.claims[i-1].offset<=out.claims[i].offset)continue;
        const auto claim=out.claims[i];
        auto j=i;
        do {out.claims[j]=out.claims[j-1];--j;}
        while(j && out.claims[j-1].offset>claim.offset);
        out.claims[j]=claim;
    }
    out.epoch=producer_epoch;out.count=count;out.qwc=static_cast<unsigned>(bytes.size()/16);
    out.stream=bytes;
    return valid(out);
}

// The retail field writer normally emits the same PACKED quad into SPR,
// not RAM. Preserve its exact cell ownership across either 8 KiB bank.
// Overlapping snapshots cover all original QWs (11 for a quad, 7 for a
// rectangle), including identical-byte overwrites after source completion.
namespace scratch_cells {
inline constexpr unsigned scratch_base=0x70000000u, dma_base=0x80000000u;
struct Pending {
    unsigned offset{},length{};
    Proof proof{};
    std::array<std::uint8_t,quad_bytes> packet{};
    std::array<scratch_revision::Snapshot,3> revisions{};
};
inline std::array<std::array<Pending,capacity>,2> banks;
struct Batch { unsigned display{}, count{}, transfer_bytes{}, high{}; };
inline std::array<Batch,2> batches{};
inline std::uint64_t producer_epoch{};
inline void discard() noexcept {batches={};}
inline void sync() noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if(id!=producer_epoch){discard();producer_epoch=id;}
}
inline bool has_pending() noexcept {sync();return batches[0].count || batches[1].count;}
inline bool stage(unsigned display,unsigned offset,std::span<const std::uint8_t> packet,const Proof &proof) noexcept {
    sync();
    const auto length=packet_size(proof);
    if(!producer_epoch || (offset&15u) || offset>=2*bank_bytes ||
       offset%bank_bytes>bank_bytes-length || !valid_proof(packet,proof))return false;
    const auto bank=offset/bank_bytes;
    auto &list=banks[bank];auto &batch=batches[bank];
    if(batch.display!=display || batch.transfer_bytes)batch={display};
    auto &count=batch.count;
    // Normal packet output advances the cursor. Only a write below the
    // greatest live end can overlap a receipt, even after out-of-order staging.
    const auto end=offset+length;
    if(offset<batch.high) [[unlikely]] {
        unsigned keep=0,high=0;
        for(unsigned i=0;i<count;++i) {
            const auto &old=list[i];
            const auto old_end=old.offset+old.length;
            if(old_end<=offset || end<=old.offset) {
                if(keep!=i)list[keep]=old;
                ++keep;
                if(old_end>high)high=old_end;
            }
        }
        count=keep;batch.high=high;
    }
    if(count==capacity)return false;
    const bool rect=length==rect_bytes;
    const std::array revisions{scratch_revision::snapshot80(offset),
        scratch_revision::snapshot80(offset+(rect?32u:64u)),
        rect?scratch_revision::Snapshot{}:scratch_revision::snapshot80(offset+96)};
    if(!revisions[0].epoch || !revisions[1].epoch || (!rect && !revisions[2].epoch))return false;
    // Only this synchronous writer borrows the proof. Fill its final slot
    // once, then expose it to the next DMA seal by advancing the count.
    auto &claim=list[count];
    claim.offset=offset;claim.length=length;claim.proof=proof;claim.revisions=revisions;
    std::memcpy(claim.packet.data(),packet.data(),length);
    if(end>batch.high)batch.high=end;
    ++count;
    return true;
}
inline void arm(unsigned display,unsigned bank,unsigned qwc) noexcept {
    sync();
    if(bank!=scratch_base && bank!=scratch_base+bank_bytes)return;
    auto &batch=batches[(bank-scratch_base)/bank_bytes];
    if(batch.display!=display || !qwc || qwc>bank_bytes/16){batch={};return;}
    if(batch.count)batch.transfer_bytes=qwc*16;
}
inline void retire(unsigned address,std::size_t bytes) noexcept {
    sync();
    if(!(address&dma_base) || !bytes)return;
    const auto begin=address&(2*bank_bytes-1u);
    // A partial/unaligned/wrapping transfer cannot preserve a claim it
    // touched. Preserve the other bank only when its range is disjoint.
    if(bytes>2*bank_bytes-begin){discard();return;}
    for(unsigned bank=0;bank<2;++bank) {
        if(begin>= (bank+1)*bank_bytes || begin+bytes<=bank*bank_bytes)continue;
        batches[bank]={};
    }
}
inline bool append(unsigned address,std::span<const std::uint8_t> bytes,bool normal,Message &out) noexcept {
    sync();
    if(address!=dma_base && address!=dma_base+bank_bytes){retire(address,bytes.size());return false;}
    const auto bank=(address-dma_base)/bank_bytes;
    const auto batch=std::exchange(batches[bank],Batch{}); // single-use even on rejection
    if(!batch.count || !normal || !current(producer_epoch) || !batch.transfer_bytes ||
       bytes.size()!=batch.transfer_bytes)return false;
    unsigned accepted=0;
    for(unsigned i=0;i<batch.count;++i) {
        const auto &p=banks[bank][i];
        const auto offset=p.offset-bank*bank_bytes;
        const auto length=p.length;
        const auto revision_end=p.revisions.begin()+(length==rect_bytes?2:3);
        if(offset>bytes.size() || bytes.size()-offset<length ||
           std::memcmp(bytes.data()+offset,p.packet.data(),length) ||
           !std::all_of(p.revisions.begin(),revision_end,scratch_revision::matches))continue;
        out.claims[accepted++]={offset,p.proof};
    }
    if(!accepted)return false;
    const auto by_offset=[](const auto &x,const auto &y){return x.offset<y.offset;};
    const auto end=out.claims.begin()+accepted;
    if(!std::is_sorted(out.claims.begin(),end,by_offset))
        std::sort(out.claims.begin(),end,by_offset);
    out.epoch=producer_epoch;out.qwc=unsigned(bytes.size()/16);out.count=accepted;
    out.stream=bytes;
    return valid(out);
}
} // namespace scratch_cells

inline bool stage_rect(unsigned display,unsigned address,std::span<const std::uint8_t,rect_bytes> packet,
                       const Proof &proof) noexcept {
    if(!rectangle(proof))return false;
    if(address>=scratch_cells::scratch_base)
        return scratch_cells::stage(display,address-scratch_cells::scratch_base,packet,proof);
    return stage(address,packet,proof);
}


// Render-thread stack scope around one actual XYZF2 descriptor. Only an
// ordinary completed GS kick with this matching effective state can consume it.
struct Kick { Cell cell; std::uint64_t tex0; unsigned attr; };
inline thread_local const Kick *active;
struct Scope {
    const Kick *prior;
    explicit Scope(const Kick &k) noexcept:prior(active){active=prior?nullptr:&k;}
    ~Scope(){active=prior;}
};

namespace quad_kick {
// The primary native scene keeps its camera even when no motion layer is captured.
inline std::atomic<bool> camera_enabled{false};
enum class CameraResult : std::uint8_t { pending, refused, ready };
struct Endpoint {
    std::uint32_t ordinal;
    std::uint64_t part, lifetime;
    scene_source::Qmap source{};
};
struct Kick {
    Endpoint endpoint;
    const std::uint8_t *payload;
    const TypedQuad *quad;
    bool consumed{};
    CameraResult camera_result{};
    // Same immutable source camera for both synchronous strip triangles.
    std::array<std::array<std::uint32_t,3>,4> camera_xyz{};
};
inline thread_local Kick *active;
// Both XYZF kicks of a complete tag share one validated endpoint. Its
// active pointer exists only during each immediate vertex kick.
struct Packet {
    Kick claim;
    bool eligible;
    Packet(const Proof &p,const std::uint8_t *data,const TypedQuad *quad=nullptr) noexcept
        :claim{{0,p.motion.part,p.motion.lifetime,p.source},data,quad},
         eligible(p.motion.part && current(p.motion.lifetime>>32) && scene_source::valid(p.source)) {}
};
class Armed {
    Kick *prior_;
public:
    Armed(Packet &packet,unsigned ordinal) noexcept :prior_(active) {
        auto &claim=packet.claim;
        claim.endpoint.ordinal=ordinal;
        claim.consumed=false;
        active=prior_ || !packet.eligible || ordinal>1 ? nullptr : &claim;
    }
    ~Armed(){active=prior_;}
    Armed(const Armed &)=delete;
    Armed &operator=(const Armed &)=delete;
};

// Called from the ordinary raster intake, including the atlas cell path.
// Match the actual assembler queue; retain the original stock shape, setup
// and resource instead of submitting a second typed draw.
template<bool Consume,class State,class Vertex>
inline const Endpoint *check(const State &s,const Vertex *v,int count) noexcept {
    auto *k=active;
    if(!k || k->consumed)return nullptr;
    if constexpr(Consume)k->consumed=true;
    if(count!=3 || !current(k->endpoint.lifetime>>32))return nullptr;
    const auto *p=k->payload;
    const auto ctx=context(p-16);
    const auto attr=(s.prmodecont&1u)?s.prim:((s.prim&7u)|(s.prmode&~7ull));
    if(attr!=(0x174u|(ctx<<9)) || s.ctx[ctx].tex0!=word<std::uint64_t>(p+16))return nullptr;
    for(unsigned i=0;i<3;++i) {
        const unsigned corner=k->endpoint.ordinal+i;
        const auto &a=v[i];
        if(a.r!=p[0] || a.g!=p[4] || a.b!=p[8] || a.a!=p[12])return nullptr;
        if(k->quad) {
            const auto &q=k->quad->vertices[corner];
            if(a.x!=q.x || a.y!=q.y || a.z!=q.z() || a.f!=q.fog() || a.u!=q.u || a.v!=q.v)return nullptr;
        } else {
            const auto *uv=p+32+32*corner;
            const auto *xyz=uv+16;
            if(a.x!=word<std::uint16_t>(xyz) || a.y!=word<std::uint16_t>(xyz+4) ||
               a.z!=((word<std::uint32_t>(xyz+8)>>4)&0xffffffu) || a.f!=((word<std::uint32_t>(xyz+12)>>4)&255u) ||
               a.u!=(word<std::uint16_t>(uv)&0x3fffu) || a.v!=(word<std::uint16_t>(uv+4)&0x3fffu))return nullptr;
        }
    }
    return &k->endpoint;
}
template<class State,class Vertex>
inline std::optional<Endpoint> match(const State &s,const Vertex *v,int count) noexcept {
    if(const auto *endpoint=check<true>(s,v,count))return *endpoint;
    return {};
}

// Look ahead without claiming a raster: a refused typed consumer must leave
// the original cell path and its motion receipt intact.
template<class State,class Vertex>
inline const Endpoint *peek(const State &s,const Vertex *v,int count) noexcept {
    return check<false>(s,v,count);
}
} // namespace quad_kick
}

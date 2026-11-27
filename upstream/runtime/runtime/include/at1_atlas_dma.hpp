#pragma once
// Value-owned metadata for the original Qmap PACKED quad. No guest memory
// crosses the DMA boundary; unsupported streams still deliver original bytes.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>
#include "ps2/scratch_revision.hpp"

namespace ps2::gs { struct State; struct Vertex; }

namespace ps2::atlas_dma {
inline constexpr unsigned quad_words=11, quad_bytes=quad_words*16, capacity=48, bank_bytes=8192;
inline constexpr std::uint32_t ram_bytes=32u<<20;
struct Cell { std::uint16_t left,top,right,bottom; };
// Bound once by the GPU owner before normal execution. Without that consumer
// the writer does not stage a claim and the original GS path remains intact.
using Consumer = void (*)(const gs::State &,const gs::Vertex *,int,Cell);
inline Consumer consumer;
struct Claim { std::uint32_t offset; Cell cell; };
// A draw created by the native scene owner, not a replacement GIF packet.
// offset is the byte position BEFORE the next original tag (or at stream end).
struct SideQuad {
    struct Vertex { std::uint32_t x16, y16, z, u16, v16; };
    std::array<Vertex,4> strip;
    std::uint64_t tex0;
    std::uint32_t offset;
    std::uint8_t context;
    std::uint32_t fog_color{0x1000000u}; // sentinel preserves the inherited GS fog color
    std::uint8_t fog{255};
    std::uint32_t rgba{0x80808080u};
    // Optional exact type-50 cell. Reversed bounds mean no cell ownership.
    // Keep plain integer fields: queued bytes never decode to a C++ bool.
    Cell cell{1,1,0,0};
};
inline void (*side_consumer)(const gs::State &,std::span<const SideQuad>){};
// The source's final empty flush has no guest DMA to carry its admitted
// side draws. Bind its publisher to the ordinary ordered GIF transport,
// never directly to the render-thread consumer above.
inline bool (*side_only_publisher)(std::uint64_t,std::span<const SideQuad>){};
// A render working set, not a limit on geometry in an original bank. Culled
// side quads consume no guest QW, so one tag boundary can own any list length.
inline constexpr unsigned side_batch_size=16;
struct Message {
    std::uint64_t epoch;
    std::uint32_t qwc, count, side_count;
    std::array<Claim,capacity> claims;
    std::vector<SideQuad> sides;
    std::array<std::uint8_t,bank_bytes> stream;
};
struct WireHeader {
    std::uint64_t epoch;
    std::uint32_t count, side_count;
};
static_assert(sizeof(WireHeader)==16 && std::is_trivially_copyable_v<Claim> &&
              std::is_trivially_copyable_v<SideQuad> && std::is_standard_layout_v<SideQuad>);
// Ring::post has a 32-bit byte length. Refuse only an unrepresentable envelope
// or allocation failure, never a scene-dependent fixed quad count.
inline constexpr auto max_side_count=(UINT32_MAX-bank_bytes-sizeof(WireHeader)-capacity*sizeof(Claim))/sizeof(SideQuad);
using WireBuffer=std::vector<std::uint8_t>;
inline std::atomic<std::uint64_t> epoch{1};
inline bool current(std::uint64_t id) noexcept { return id && id==epoch.load(std::memory_order_relaxed); }
inline void reset_epoch() noexcept {
    auto id=epoch.load(std::memory_order_relaxed);
    while(id && !epoch.compare_exchange_weak(id,id==UINT64_MAX?0:id+1,std::memory_order_relaxed)) {}
}

template<class T> inline T word(const std::uint8_t *p) noexcept {
    T result;
    std::memcpy(&result,p,sizeof result);
    return result;
}
inline unsigned context(const std::uint8_t *tag) noexcept { return (word<std::uint64_t>(tag)>>56)&1u; }
inline bool quad(std::span<const std::uint8_t,quad_bytes> packet,Cell cell) noexcept {
    const auto *p=packet.data();
    const unsigned ctx=context(p);
    if(word<std::uint64_t>(p)!=(0xa0ba400000008001ull|(std::uint64_t(ctx)<<56)) ||
       word<std::uint64_t>(p+8)!=0xffffff4343434361ull+std::uint64_t(ctx)*16 ||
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
// A byte offset alone does not establish ordering: it may point into the
// data of a tag (including IMAGE). Prove all offsets against the complete
// original stream before making ANY side draw visible to the consumer.
template<class ReadSide>
inline bool valid_side_records(std::span<const std::uint8_t> stream, unsigned count, ReadSide read) noexcept {
    const auto qwc=stream.size()/16;
    unsigned at=0;
    const auto advance=[&] {
        const auto tag=word<std::uint64_t>(stream.data()+at*16);
        const auto loops=unsigned(tag)&0x7fffu, mode=unsigned(tag>>58)&3u, regs=unsigned(tag>>60)&15u;
        const auto data=loops*(regs ? regs : 16u);
        const auto payload=mode==0 ? data : mode==1 ? (data+1)/2 : loops;
        if(payload>=qwc-at) return false;
        at+=payload+1;
        return true;
    };
    for(unsigned i=0;i<count;++i) {
        const auto [offset, ctx]=read(i);
        if(ctx>1 || offset>stream.size()) return false;
        while(at*16<offset) if(!advance()) return false;
        if(at*16!=offset) return false;
    }
    while(at<qwc) if(!advance()) return false;
    return true;
}
template<class ReadClaim>
inline bool valid_claim_records(std::span<const std::uint8_t> stream, unsigned count, ReadClaim read) noexcept {
    if(stream.size()<quad_bytes || !count || count>capacity) return false;
    unsigned end=0;
    for(unsigned i=0;i<count;++i) {
        const auto c=read(i);
        if((c.offset&15) || c.offset<end || c.offset>stream.size()-quad_bytes ||
           !quad(std::span<const std::uint8_t,quad_bytes>(stream.data()+c.offset,quad_bytes),c.cell))return false;
        end=c.offset+quad_bytes;
    }
    return true;
}
struct SidePosition { std::uint32_t offset; std::uint8_t context; };
inline bool valid(const Message &m) noexcept {
    if(!m.qwc || m.qwc>bank_bytes/16) return false;
    const auto stream=std::span(m.stream).first(m.qwc*16);
    // Both metadata families can belong to one original scratch bank.
    // They describe different draws at the same ordered GIF frontier.
    return (m.count || m.side_count) && m.side_count==m.sides.size() &&
        m.side_count<=max_side_count &&
        (!m.count || valid_claim_records(stream,m.count,[&](unsigned i) { return m.claims[i]; })) &&
        (!m.side_count || valid_side_records(stream,m.side_count,[&](unsigned i) {
            return SidePosition{m.sides[i].offset,m.sides[i].context};
        }));
}

// The original stream is the first bounded prefix of every queue item. Even
// malformed/stale metadata can fall back to its unchanged GIF bytes once.
inline std::span<const std::uint8_t> original_bytes(unsigned qwc,std::span<const std::uint8_t> wire) noexcept {
    if(!qwc || qwc>bank_bytes/16 || wire.size()<qwc*16)return {};
    return wire.first(qwc*16);
}
inline std::span<const std::uint8_t> encode(const Message &m,WireBuffer &storage) noexcept {
    if(!valid(m))return {};
    const WireHeader header{m.epoch,m.count,m.side_count};
    const auto bytes=std::size_t(m.qwc)*16+sizeof header+m.count*sizeof(Claim)+m.sides.size()*sizeof(SideQuad);
    if(bytes>UINT32_MAX)return {};
    try { storage.resize(bytes); } catch(const std::bad_alloc &) { return {}; }
    auto *dst=storage.data();
    const auto append=[&](const void *src,std::size_t n){if(n)std::memcpy(dst,src,n);dst+=n;};
    append(m.stream.data(),m.qwc*16);
    append(&header,sizeof header);
    append(m.claims.data(),m.count*sizeof(Claim));
    append(m.sides.data(),m.sides.size()*sizeof(SideQuad));
    return storage;
}
struct WireView {
    WireHeader header{};
    std::span<const std::uint8_t> stream, records;
    std::span<const std::uint8_t> claim_bytes() const noexcept {
        return records.first(std::size_t(header.count)*sizeof(Claim));
    }
    std::span<const std::uint8_t> side_bytes() const noexcept {
        return records.subspan(std::size_t(header.count)*sizeof(Claim));
    }
    bool valid() const noexcept {
        if(records.empty() || header.count>capacity || header.side_count>max_side_count ||
           records.size()!=std::size_t(header.count)*sizeof(Claim)+std::size_t(header.side_count)*sizeof(SideQuad))
            return false;
        return (!header.count || valid_claim_records(stream,header.count,[&](unsigned i) {
            return word<Claim>(claim_bytes().data()+std::size_t(i)*sizeof(Claim));
        })) && (!header.side_count || valid_side_records(stream,header.side_count,[&](unsigned i) {
            const auto *p=side_bytes().data()+std::size_t(i)*sizeof(SideQuad);
            return SidePosition{word<std::uint32_t>(p+offsetof(SideQuad,offset)),p[offsetof(SideQuad,context)]};
        }));
    }
};
// Borrow from the queue item only for the duration of its consumer. The next
// queue still takes an owned copy; this view never survives either queue call.
inline WireView view_wire(unsigned qwc,std::span<const std::uint8_t> wire) noexcept {
    const auto original=original_bytes(qwc,wire);
    if(original.empty() || wire.size()>UINT32_MAX)return {};
    const auto suffix=wire.subspan(original.size());
    if(suffix.size()<sizeof(WireHeader))return {};
    const auto header=word<WireHeader>(suffix.data());
    if(header.count>capacity || header.side_count>max_side_count ||
       (!header.count && !header.side_count)) return {};
    const auto records=suffix.subspan(sizeof header);
    const auto bytes=std::size_t(header.count)*sizeof(Claim)+std::size_t(header.side_count)*sizeof(SideQuad);
    if(records.size()!=bytes)return {};
    return {header,original,records};
}
inline bool decode(unsigned qwc,std::span<const std::uint8_t> wire,Message &m) noexcept {
    const auto view=view_wire(qwc,wire);
    if(!current(view.header.epoch) || !view.valid())return false;
    const auto &header=view.header;
    try { m.sides.resize(header.side_count); } catch(const std::bad_alloc &) { return false; }
    m.epoch=header.epoch;m.qwc=qwc;m.count=header.count;m.side_count=header.side_count;
    std::memcpy(m.stream.data(),view.stream.data(),view.stream.size());
    if(header.count)std::memcpy(m.claims.data(),view.claim_bytes().data(),view.claim_bytes().size());
    if(header.side_count)std::memcpy(m.sides.data(),view.side_bytes().data(),view.side_bytes().size());
    return true;
}

// A separate envelope for a proven final zero-QWC frontier. It contains no
// original GIF prefix and has no legacy replay path: malformed or stale
// metadata is discarded, never reinterpreted as a guest packet.
namespace side_only {
inline constexpr std::uint32_t signature=0x31534d51u; // QMS1
struct Header {
    std::uint64_t epoch;
    std::uint32_t count, format;
};
static_assert(sizeof(Header)==16 && std::is_trivially_copyable_v<Header>);

inline bool valid_quads(std::span<const SideQuad> quads) noexcept {
    if(quads.empty() || quads.size()>max_side_count)return false;
    for(const auto &q:quads)if(q.offset || q.context>1)return false;
    return true;
}
struct View {
    Header header{};
    std::span<const std::uint8_t> records;
    bool valid() const noexcept {
        if(!current(header.epoch) || header.format!=signature || !header.count ||
           header.count>max_side_count || records.size()!=std::size_t(header.count)*sizeof(SideQuad))return false;
        // Authenticate every record before delivering even the first batch.
        for(unsigned i=0;i<header.count;++i) {
            const auto *p=records.data()+std::size_t(i)*sizeof(SideQuad);
            if(word<std::uint32_t>(p+offsetof(SideQuad,offset)) || p[offsetof(SideQuad,context)]>1)return false;
        }
        return true;
    }
};
inline View view_wire(std::span<const std::uint8_t> wire) noexcept {
    if(wire.size()<sizeof(Header) || wire.size()>UINT32_MAX)return {};
    return {word<Header>(wire.data()),wire.subspan(sizeof(Header))};
}
inline std::span<const std::uint8_t> encode(std::uint64_t id,std::span<const SideQuad> quads,
                                          WireBuffer &storage) noexcept {
    if(!current(id) || !valid_quads(quads))return {};
    const Header header{id,static_cast<std::uint32_t>(quads.size()),signature};
    const auto bytes=sizeof header+quads.size_bytes();
    if(bytes>UINT32_MAX)return {};
    try { storage.resize(bytes); } catch(const std::bad_alloc &) { return {}; }
    std::memcpy(storage.data(),&header,sizeof header);
    std::memcpy(storage.data()+sizeof header,quads.data(),quads.size_bytes());
    return storage;
}
template<class Consumer>
inline bool consume(std::span<const std::uint8_t> wire,Consumer &&emit) {
    const auto view=view_wire(wire);
    if(!view.valid())return false;
    std::array<SideQuad,side_batch_size> batch;
    for(unsigned first=0;first<view.header.count;) {
        const auto count=std::min(side_batch_size,view.header.count-first);
        std::memcpy(batch.data(),view.records.data()+std::size_t(first)*sizeof(SideQuad),count*sizeof(SideQuad));
        emit(std::span<const SideQuad>(batch).first(count));
        first+=count;
    }
    return true; // transport delivery, not a claim of successful rasterization
}
} // namespace side_only

// EE thread only. Observe physical RAM writes after reservation, even if they
// restore the same bytes. Two display banks may be alive before DMA. The cheap
// union-envelope test avoids traversing pending records for ordinary stores.
struct Pending { std::uint32_t at; Cell cell; std::array<std::uint8_t,quad_bytes> packet; };
inline std::array<Pending,capacity*2> pending;
inline unsigned used;
inline std::uint32_t low=ram_bytes,high;
inline std::uint64_t producer_epoch;
inline void rebind() noexcept {
    low=ram_bytes;high=0;
    for(unsigned i=0;i<used;++i){const auto at=pending[i].at;if(at<low)low=at;if(at+quad_bytes>high)high=at+quad_bytes;}
}
inline void clear() noexcept { used=0; low=ram_bytes; high=0; }
inline bool overlaps(std::uint64_t lo,std::uint64_t hi,const Pending &p) noexcept {return lo<p.at+quad_bytes && p.at<hi;}
inline void written(std::uint32_t address,unsigned size) noexcept {
    const auto at=address&0x1fffffffu;
    const auto end=std::uint64_t(at)+size;
    if(at>=high || end<=low || !size)return;
    unsigned keep=0;
    for(unsigned i=0;i<used;++i)if(!overlaps(at,end,pending[i]))pending[keep++]=pending[i];
    if(keep!=used){used=keep;rebind();}
}
inline void stage(std::uint32_t at,std::span<const std::uint8_t,quad_bytes> bytes,Cell cell) noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if(id!=producer_epoch){clear();producer_epoch=id;}
    if(!id || !at || (at&15) || at>ram_bytes-quad_bytes || used==pending.size() || !quad(bytes,cell))return;
    auto &out=pending[used++];out.at=at;out.cell=cell;
    std::memcpy(out.packet.data(),bytes.data(),quad_bytes);
    if(at<low)low=at;
    if(at+quad_bytes>high)high=at+quad_bytes;
}
inline bool seal(std::uint32_t address,std::span<const std::uint8_t> bytes,bool normal,Message &out) noexcept {
    const auto at=address&0x1fffffffu;
    if(!current(producer_epoch)){clear();return false;}
    // Do not let a scratch transfer retire a disjoint RAM owner. Partial and
    // unsupported RAM transfers DO retire their overlapped claims.
    if((address&0x80000000u) || at>=high || std::uint64_t(at)+bytes.size()<=low)return false;
    const bool admissible=normal && !(at&15) && bytes.size()>=quad_bytes && bytes.size()<=bank_bytes &&
                          !(bytes.size()&15) && at<ram_bytes && bytes.size()<=ram_bytes-at;
    unsigned count=0,keep=0;
    for(unsigned i=0;i<used;++i) {
        const auto &p=pending[i];
        if(!overlaps(at,std::uint64_t(at)+bytes.size(),p)){pending[keep++]=p;continue;}
        if(!admissible || p.at<at || p.at-at>bytes.size()-quad_bytes ||
           std::memcmp(p.packet.data(),bytes.data()+p.at-at,quad_bytes))continue;
        if(count<capacity)out.claims[count++]={p.at-at,p.cell};
    }
    used=keep;rebind();
    if(!count)return false;
    // The writer normally appends in order even across bank flips. Stable
    // sort here rather than requiring chronological addresses across callers.
    for(unsigned i=1;i<count;++i){auto c=out.claims[i];unsigned j=i;while(j && out.claims[j-1].offset>c.offset){out.claims[j]=out.claims[j-1];--j;}out.claims[j]=c;}
    out.epoch=producer_epoch;out.count=count;out.side_count=0;out.sides.clear();out.qwc=static_cast<unsigned>(bytes.size()/16);
    std::memcpy(out.stream.data(),bytes.data(),bytes.size());
    return valid(out);
}

// The retail field writer normally emits the same PACKED quad into SPR,
// not RAM. Preserve its exact cell ownership across either 8 KiB bank.
// A three-snapshot cover (0..79,64..143,96..175) authenticates all 11 QW,
// including identical-byte overwrites after the source owner completes.
namespace scratch_cells {
inline constexpr unsigned scratch_base=0x70000000u, dma_base=0x80000000u;
struct Pending {
    unsigned offset{};
    Cell cell{};
    std::array<std::uint8_t,quad_bytes> packet{};
    std::array<scratch_revision::Snapshot,3> revisions{};
};
inline std::array<std::array<Pending,capacity>,2> banks;
struct Batch { unsigned display{}, count{}, transfer_bytes{}; };
inline std::array<Batch,2> batches{};
inline std::uint64_t producer_epoch{};
inline void discard() noexcept {batches={};}
inline void sync() noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if(id!=producer_epoch){discard();producer_epoch=id;}
}
inline bool has_pending() noexcept {sync();return batches[0].count || batches[1].count;}
inline void stage(unsigned display,unsigned offset,std::span<const std::uint8_t,quad_bytes> packet,Cell cell) noexcept {
    sync();
    if(!producer_epoch || (offset&15u) || offset>=2*bank_bytes ||
       offset%bank_bytes>bank_bytes-quad_bytes || !quad(packet,cell))return;
    const auto bank=offset/bank_bytes;
    auto &list=banks[bank];auto &batch=batches[bank];
    if(batch.display!=display || batch.transfer_bytes)batch={display};
    auto &count=batch.count;
    // A later source invocation can reuse the same scratch range. Retire
    // overlapping older claims even if their bytes happen to match.
    unsigned keep=0;
    for(unsigned i=0;i<count;++i)
        if(list[i].offset+quad_bytes<=offset || offset+quad_bytes<=list[i].offset)list[keep++]=list[i];
    count=keep;
    if(count==capacity)return;
    Pending claim;
    claim.offset=offset;claim.cell=cell;
    std::memcpy(claim.packet.data(),packet.data(),quad_bytes);
    claim.revisions={scratch_revision::snapshot80(offset),scratch_revision::snapshot80(offset+64),
                     scratch_revision::snapshot80(offset+96)};
    if(std::any_of(claim.revisions.begin(),claim.revisions.end(),[](const auto &s){return !s.epoch;}))return;
    list[count++]=std::move(claim);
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
        if(offset>bytes.size() || bytes.size()-offset<quad_bytes ||
           std::memcmp(bytes.data()+offset,p.packet.data(),quad_bytes) ||
           !std::all_of(p.revisions.begin(),p.revisions.end(),scratch_revision::matches))continue;
        out.claims[accepted++]={offset,p.cell};
    }
    if(!accepted)return false;
    std::sort(out.claims.begin(),out.claims.begin()+accepted,[](const auto &x,const auto &y){return x.offset<y.offset;});
    out.epoch=producer_epoch;out.qwc=unsigned(bytes.size()/16);out.count=accepted;
    std::memcpy(out.stream.data(),bytes.data(),bytes.size());
    return valid(out);
}
} // namespace scratch_cells

// EE-owner only. An admitted pre-cull quad shares the lifetime of this
// original bank. The authenticated flush arms only its exact normal channel-2
// DMA. No counter increments, scratch writes or additional DMA are needed.
namespace sides {
inline constexpr std::uint32_t scratch_base=0x70000000u, dma_base=0x80000000u;
struct Pending {
    std::vector<SideQuad> quads;
    std::vector<scratch_revision::LaneSnapshot> prefix;
    std::uint64_t epoch{};
    std::uint32_t display{}, bank{}, count{}, transfer_bytes{};
    bool refused{}, empty_frontier{};
};
inline Pending pending;

inline void discard() noexcept {
    pending.count=0;
    pending.transfer_bytes=0;
    pending.refused=false;
    pending.empty_frontier=false;
}

// Only the EE calls this, when later graphics or a present is submitted.
// It revokes an unpublished zero-prefix interpretation, not the ordinary
// bank/DMA proof or an envelope already owned by the ordered queues.
inline void invalidate_empty_frontier() noexcept {
    if(pending.count)pending.empty_frontier=false;
}

inline bool stage(std::uint32_t display,std::uint32_t bank,const SideQuad &q) noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if(id!=pending.epoch) { discard(); pending.epoch=id; }
    if(!id || pending.refused || (bank!=scratch_base && bank!=scratch_base+bank_bytes) ||
       q.offset>bank_bytes || (q.offset&15u)) return false;
    if(!pending.count) { pending.display=display; pending.bank=bank; pending.empty_frontier=true; }
    if(display!=pending.display || bank!=pending.bank || pending.count==max_side_count || pending.transfer_bytes ||
       (pending.count && q.offset<pending.quads[pending.count-1].offset)) {
        discard(); pending.refused=true; return false;
    }
    try {
        if(pending.count==pending.quads.size())pending.quads.push_back(q);
        if(pending.count==pending.prefix.size())pending.prefix.emplace_back();
    } catch(const std::bad_alloc &) { discard();pending.refused=true;return false; }
    pending.quads[pending.count]=q;
    if(q.offset) pending.prefix[pending.count]=scratch_revision::snapshot64(bank-scratch_base+q.offset-8);
    ++pending.count;
    return true;
}

inline void arm(std::uint32_t display,std::uint32_t bank,std::uint32_t dma_qwc) noexcept {
    if(!pending.count) return;
    pending.transfer_bytes=0;
    if(!current(pending.epoch) || pending.display!=display || pending.bank!=bank ||
       !dma_qwc || dma_qwc>bank_bytes/16) return;
    pending.transfer_bytes=dma_qwc*16;
}

inline bool armed() noexcept { return pending.transfer_bytes!=0; }

inline bool seal(std::uint32_t address,std::span<const std::uint8_t> bytes,bool normal,Message &out) noexcept {
    if(!armed()) return false;
    const auto count=pending.count;
    const auto size=pending.transfer_bytes;
    discard(); // single use, even if a competing consumer or boundary refuses
    if(!normal || !current(pending.epoch) || address!=dma_base+(pending.bank-scratch_base) || bytes.size()!=size) return false;
    out.sides.clear();
    try {
        for(unsigned i=0;i<count;++i) {
            const auto &q=pending.quads[i];
            // Each side record witnesses its own original frontier. A
            // rewritten tail revokes these quads, not every earlier/later
            // independent native draw in the same authenticated DMA.
            if(q.offset>size || (q.offset && !scratch_revision::matches64(pending.prefix[i]))) continue;
            if(out.sides.empty())out.sides.reserve(count);
            out.sides.push_back(q);
        }
    } catch(const std::bad_alloc &) { out.sides.clear();return false; }
    if(out.sides.empty())return false;
    out.epoch=pending.epoch; out.count=0; out.side_count=unsigned(out.sides.size()); out.qwc=size/16;
    std::memcpy(out.stream.data(),bytes.data(),size);
    return valid(out);
}

// Called only by the authenticated final empty-flush source wrapper. It
// retires this bank once even if a boundary, allocation or consumer refuses.
// The vector remains owned here until the publisher has copied the envelope.
inline bool finish_empty(std::uint32_t display,std::uint32_t bank) {
    const auto count=pending.count;
    const auto id=pending.epoch;
    const bool admissible=current(id) && !pending.refused && pending.empty_frontier && !pending.transfer_bytes &&
        pending.display==display && pending.bank==bank &&
        (bank==scratch_base || bank==scratch_base+bank_bytes) &&
        count && count<=pending.quads.size() && side_only_publisher && side_consumer;
    discard();
    if(!admissible)return false;
    const auto quads=std::span<const SideQuad>(pending.quads).first(count);
    if(!side_only::valid_quads(quads))return false;
    return side_only_publisher(id,quads);
}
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
}

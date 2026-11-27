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
// Only cells of actual emitted GIF quads cross this boundary. The reserved
// word keeps the prefix layout stable and rejects obsolete mixed envelopes.
struct Message {
    std::uint64_t epoch;
    std::uint32_t qwc, count;
    std::array<Claim,capacity> claims;
    std::array<std::uint8_t,bank_bytes> stream;
};
struct WireHeader {
    std::uint64_t epoch;
    std::uint32_t count, reserved;
};
static_assert(sizeof(WireHeader)==16 && std::is_trivially_copyable_v<Claim>);
using WireBuffer=std::vector<std::uint8_t>;
inline std::atomic<std::uint64_t> epoch{1};
inline bool current(std::uint64_t id) noexcept { return id && id==epoch.load(std::memory_order_relaxed); }
inline void reset_epoch() noexcept {
    auto id=epoch.load(std::memory_order_relaxed);
    while(id && !epoch.compare_exchange_weak(id,id==UINT64_MAX?0:id+1,std::memory_order_relaxed)) {}
}

// EE-only revisions for the live type-50 Qmap slot, not the transient
// packet/bank. A slot rebinding (even to identical values) starts a new
// incarnation. Ordinary animation modifies the separately owned data record.
namespace sprite_lifetimes {
struct Owner {
    std::uint32_t slot, descriptor, row, data, chart;
    bool operator==(const Owner &) const = default;
};
struct Lease { Owner owner{}; std::uint32_t birth{}; };
inline std::array<Lease,128> leases{};
inline unsigned next{};
inline std::uint32_t serial{}, low=ram_bytes, high{};
inline std::uint64_t producer_epoch{};
inline void written(std::uint32_t begin,std::uint64_t end) noexcept {
    if(begin>=high || end<=low)return;
    for(auto &lease:leases) if(lease.birth) {
        const auto slot=lease.owner.slot;
        if ((begin<slot+4u && end>slot) || (begin<slot+33u && end>slot+32u) ||
            (begin<slot+40u && end>slot+36u)) lease.birth=0;
    }
}
inline std::uint64_t bind(Owner owner) noexcept {
    const auto id=epoch.load(std::memory_order_relaxed);
    if (!id || id>UINT32_MAX) return 0;
    if (producer_epoch!=id) {
        producer_epoch=id; leases={}; next=serial=high=0; low=ram_bytes;
    }
    Lease *free=nullptr;
    for(auto &lease:leases) {
        if(lease.birth && lease.owner==owner) return (id<<32)|lease.birth;
        if(lease.owner.slot==owner.slot) lease.birth=0;
        if(!free && !lease.birth) free=&lease;
    }
    if(serial==UINT32_MAX)return 0;
    auto &lease=free ? *free : leases[next++%leases.size()];
    lease={owner,++serial}; low=std::min(low,owner.slot); high=std::max(high,owner.slot+40u);
    return (id<<32)|lease.birth;
}
} // namespace sprite_lifetimes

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
inline bool valid(const Message &m) noexcept {
    if(!m.qwc || m.qwc>bank_bytes/16) return false;
    return valid_claim_records(std::span(m.stream).first(m.qwc*16),m.count,
        [&](unsigned i) { return m.claims[i]; });
}

// The original stream is the first bounded prefix of every queue item. Even
// malformed/stale metadata can fall back to its unchanged GIF bytes once.
inline std::span<const std::uint8_t> original_bytes(unsigned qwc,std::span<const std::uint8_t> wire) noexcept {
    if(!qwc || qwc>bank_bytes/16 || wire.size()<qwc*16)return {};
    return wire.first(qwc*16);
}
inline std::span<const std::uint8_t> encode(const Message &m,WireBuffer &storage) noexcept {
    if(!valid(m))return {};
    const WireHeader header{m.epoch,m.count,0};
    const auto bytes=std::size_t(m.qwc)*16+sizeof header+m.count*sizeof(Claim);
    if(bytes>UINT32_MAX)return {};
    try { storage.resize(bytes); } catch(const std::bad_alloc &) { return {}; }
    auto *dst=storage.data();
    const auto append=[&](const void *src,std::size_t n){if(n)std::memcpy(dst,src,n);dst+=n;};
    append(m.stream.data(),m.qwc*16);
    append(&header,sizeof header);
    append(m.claims.data(),m.count*sizeof(Claim));
    return storage;
}
struct WireView {
    WireHeader header{};
    std::span<const std::uint8_t> stream, records;
    std::span<const std::uint8_t> claim_bytes() const noexcept {
        return records.first(std::size_t(header.count)*sizeof(Claim));
    }
    bool valid() const noexcept {
        if(header.reserved || !header.count || header.count>capacity ||
           records.size()!=std::size_t(header.count)*sizeof(Claim))return false;
        return valid_claim_records(stream,header.count,[&](unsigned i) {
            return word<Claim>(records.data()+std::size_t(i)*sizeof(Claim));
        });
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
    if(header.reserved || !header.count || header.count>capacity)return {};
    const auto records=suffix.subspan(sizeof header);
    const auto bytes=std::size_t(header.count)*sizeof(Claim);
    if(records.size()!=bytes)return {};
    return {header,original,records};
}
inline bool decode(unsigned qwc,std::span<const std::uint8_t> wire,Message &m) noexcept {
    const auto view=view_wire(qwc,wire);
    if(!current(view.header.epoch) || !view.valid())return false;
    const auto &header=view.header;
    m.epoch=header.epoch;m.qwc=qwc;m.count=header.count;
    std::memcpy(m.stream.data(),view.stream.data(),view.stream.size());
    std::memcpy(m.claims.data(),view.claim_bytes().data(),view.claim_bytes().size());
    return true;
}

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
    if(!size)return;
    sprite_lifetimes::written(at,end);
    if(at>=high || end<=low)return;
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
    out.epoch=producer_epoch;out.count=count;out.qwc=static_cast<unsigned>(bytes.size()/16);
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

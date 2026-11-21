#pragma once
// Value-owned metadata for the original Qmap PACKED quad. No guest memory
// crosses the DMA boundary; unsupported streams still deliver original bytes.
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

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
struct Message {
    std::uint64_t epoch;
    std::uint32_t qwc, count;
    std::array<Claim,capacity> claims;
    std::array<std::uint8_t,bank_bytes> stream;
};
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
inline bool valid(const Message &m) noexcept {
    if(m.qwc<quad_words || m.qwc>bank_bytes/16 || !m.count || m.count>capacity)return false;
    unsigned end=0;
    for(unsigned i=0;i<m.count;++i) {
        const auto &c=m.claims[i];
        if((c.offset&15) || c.offset<end || c.offset>m.qwc*16-quad_bytes ||
           !quad(std::span<const std::uint8_t,quad_bytes>(m.stream.data()+c.offset,quad_bytes),c.cell))return false;
        end=c.offset+quad_bytes;
    }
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
    out.epoch=producer_epoch;out.count=count;out.qwc=static_cast<unsigned>(bytes.size()/16);
    std::memcpy(out.stream.data(),bytes.data(),bytes.size());
    return valid(out);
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

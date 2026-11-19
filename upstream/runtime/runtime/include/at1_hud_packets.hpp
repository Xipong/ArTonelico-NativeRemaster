#pragma once
// Source ownership travels beside the original DMA bytes. The graphics owner
// never reads the guest stack, a live pointer, or the EE scratchpad tracker.
#include "at1_ui_coordinates.hpp"
#include "ps2/scratch_revision.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <type_traits>

namespace at1::hud_packets {
inline constexpr unsigned bank_bytes=8192, capacity=256;
enum class Family : std::uint32_t { party=1, encounter=2, burst=3, dialogue_advance=4 };
struct Vertex {
    std::uint32_t offset{}, owner{};
    Family family=Family::party;
    std::uint32_t reserved{};
    std::uint64_t original{}, actual{}, frame{}, epoch{};
    ui_coordinates::DisplayMetrics display{};
};
struct Claims {
    std::uint32_t count{}, reserved{};
    std::uint64_t serial{};
    std::array<Vertex,capacity> vertices{};
};
static_assert(std::is_trivially_copyable_v<Claims>);
inline std::atomic_bool enabled{false};
using FrameProvider=std::uint64_t(*)();
inline std::atomic<FrameProvider> frame_provider{nullptr};
inline std::uint64_t source_frame(){const auto fn=frame_provider.load(std::memory_order_acquire);return fn?fn():0;}
inline std::atomic<std::uint64_t> epoch{1};
inline std::uint64_t next_serial=1;
struct Pending {Vertex vertex;ps2::scratch_revision::LaneSnapshot revision;};
inline std::mutex mutex;
inline std::array<std::uint64_t,128> issued{};
inline std::array<std::array<std::optional<Pending>,bank_bytes/8>,2> pending{};
inline bool family_valid(Family f) {
    return f==Family::party || f==Family::encounter || f==Family::burst || f==Family::dialogue_advance;
}
inline bool valid(const Vertex &v,unsigned bytes) {
    return !(v.offset&7u) && bytes>=8 && v.offset<=bytes-8 && v.owner && !v.reserved &&
        family_valid(v.family) && v.frame && v.epoch && ui_coordinates::valid(v.display);
}
inline bool valid(const Claims &c,unsigned bytes) {
    if(c.reserved || c.count>capacity || (c.count&&!c.serial))return false;
    unsigned end=0;
    for(unsigned i=0;i<c.count;++i){const auto &v=c.vertices[i];
        if(!valid(v,bytes) || v.offset<end)return false;
        end=v.offset+8;
    }
    return true;
}
inline void discard_range(unsigned offset,std::size_t bytes) {
    if(!bytes)return;
    std::lock_guard lock(mutex);
    if(offset>=2*bank_bytes || bytes>2*bank_bytes-offset){for(auto &b:pending)for(auto &v:b)v.reset();return;}
    for(unsigned b=offset/bank_bytes;b<=(offset+bytes-1)/bank_bytes;++b)for(auto &v:pending[b])v.reset();
}
inline void discard_pending() {discard_range(0,2*bank_bytes);}
inline void reset() {
    discard_pending();
    std::lock_guard lock(mutex);
    issued={};
    auto value=epoch.load(std::memory_order_relaxed);
    if(value==UINT64_MAX){enabled.store(false);return;}
    epoch.store(value+1,std::memory_order_release);
}
// Called AFTER an authenticated original store. A byte-identical rewrite
// changes its lane revision and cannot resurrect this witness at DMA time.
inline bool stage(Vertex value) {
    value.epoch=epoch.load(std::memory_order_acquire);
    if(!enabled.load(std::memory_order_acquire) || !valid(value,2*bank_bytes))return false;
    const auto revision=ps2::scratch_revision::snapshot64(value.offset);
    if(!ps2::scratch_revision::matches64(revision))return false;
    std::lock_guard lock(mutex);
    pending[value.offset/bank_bytes][value.offset%bank_bytes/8]=Pending{value,revision};
    return true;
}
// A DMA attempt consumes the bank's metadata, including every rejected entry.
inline Claims seal(unsigned offset,std::span<const std::uint8_t> bytes) {
    Claims out{};
    if((offset!=0 && offset!=bank_bytes) || bytes.empty() || bytes.size()>bank_bytes || (bytes.size()&15))return out;
    std::lock_guard lock(mutex);
    auto &bank=pending[offset/bank_bytes];
    bool overflow=false;
    for(auto &slot:bank)if(slot){
        auto item=std::move(*slot);slot.reset();
        auto &v=item.vertex;
        if(!enabled.load(std::memory_order_acquire) || v.epoch!=epoch.load(std::memory_order_acquire) ||
           !ps2::scratch_revision::matches64(item.revision) || v.offset<offset || v.offset-offset+8>bytes.size())continue;
        std::uint64_t actual{};std::memcpy(&actual,bytes.data()+v.offset-offset,8);
        if(actual!=v.actual)continue;
        if(out.count==capacity){overflow=true;continue;}
        v.offset-=offset;out.vertices[out.count++]=v;
    }
    if(overflow || next_serial==UINT64_MAX){out={};return out;}
    if(out.count){
        const auto free=std::find(issued.begin(),issued.end(),0);
        if(free==issued.end())return {};
        out.serial=next_serial++;*free=out.serial;
    }
    return out;
}
inline void drop(const Claims &c) {
    std::lock_guard lock(mutex);
    for(auto &token:issued)if(token==c.serial){token=0;break;}
}
// Take once on render, or drop on any transfer/render refusal. A bounded
// token registry avoids racing a shared render cursor from EE/VU fallbacks.
inline bool accept(const Claims &c,unsigned bytes) {
    std::lock_guard lock(mutex);
    if(!c.serial)return false;
    for(auto &token:issued)if(token==c.serial){token=0;return valid(c,bytes)&&c.count;}
    return false;
}
inline const Vertex *find(const Claims &c,unsigned offset) {
    for(unsigned i=0;i<c.count;++i){const auto &v=c.vertices[i];if(v.offset==offset)return &v;if(v.offset>offset)break;}
    return nullptr;
}
struct Pair {Vertex first,second;};
inline bool same_owner(const Vertex &a,const Vertex &b) {
    return a.owner==b.owner && a.family==b.family && a.frame==b.frame && a.epoch==b.epoch && a.display==b.display;
}
inline bool current(const Pair &p) {
    return enabled.load(std::memory_order_acquire) && same_owner(p.first,p.second) &&
        p.first.epoch==epoch.load(std::memory_order_acquire);
}
// This scope exists only while the original second XYZ is consumed, or while
// an already authenticated native caption replaces that same sprite packet.
inline thread_local const Pair *active=nullptr;
class Scope {
    const Pair *previous_;
public:
    explicit Scope(const Pair *p):previous_(active){active=p&&current(*p)?p:nullptr;}
    ~Scope(){active=previous_;}
};
// Per GIF walk, never retained across a fragmented/masked transfer. Both
// endpoints must be authentic members of the same source owner and frame.
class Walker {
    const std::uint8_t *bytes_=nullptr;
    const Claims *claims_=nullptr;
    std::optional<Vertex> first_;
public:
    Walker()=default;
    Walker(const std::uint8_t *bytes,const Claims &claims):bytes_(bytes),claims_(&claims){}
    std::optional<Pair> endpoint(const std::uint8_t *word,std::uint64_t value,bool first) {
        const auto *v=bytes_&&claims_&&word>=bytes_?find(*claims_,unsigned(word-bytes_)):nullptr;
        if(!v || v->actual!=value || v->epoch!=epoch.load(std::memory_order_acquire)){first_.reset();return {};}
        if(first){first_=*v;return {};}
        auto a=std::move(first_);first_.reset();
        if(!a || !same_owner(*a,*v))return {};
        return Pair{*a,*v};
    }
    std::optional<Pair> caption(const std::uint8_t *packet) const {
        if(!bytes_ || !claims_ || packet<bytes_)return {};
        const auto offset=unsigned(packet-bytes_);
        const auto *a=find(*claims_,offset+48),*b=find(*claims_,offset+64);
        if(!a || !b || !same_owner(*a,*b))return {};
        std::uint64_t actual0{},actual1{};
        std::memcpy(&actual0,packet+48,8);std::memcpy(&actual1,packet+64,8);
        if(a->actual!=actual0 || b->actual!=actual1)return {};
        Pair p{*a,*b};return current(p)?std::optional<Pair>{p}:std::nullopt;
    }
    void clear(){first_.reset();}
};
} // namespace at1::hud_packets

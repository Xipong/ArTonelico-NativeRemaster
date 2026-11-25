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
#include <new>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace at1::hud_packets {
inline constexpr unsigned bank_bytes=8192, capacity=256;
enum class Family : std::uint32_t { party=1, encounter=2, burst=3, dialogue_advance=4, portrait_left=5, portrait_right=6, encounter_retired=7 };
constexpr int portrait_dx(Family f) noexcept {
    return f==Family::portrait_left ? -80 : f==Family::portrait_right ? 80 : 0;
}
// Both endpoints of the same sprite carry the exact ordered source intent.
// Presence is not permission to shift a primitive: only the scene recorder
// can commit the complete invocation before it exports any member.
struct PortraitTicket {
    std::uint64_t invocation{};
    std::uint16_t ordinal{}, portrait_count{}; // sprite units, not XYZ endpoints
    bool operator==(const PortraitTicket &) const = default;
};
struct Vertex {
    std::uint32_t offset{}, owner{};
    Family family=Family::party;
    std::uint32_t reserved{}; // portrait endpoint count; opt-in encounter retirement ordinal
    std::uint64_t original{}, actual{}, frame{}, epoch{};
    ui_coordinates::DisplayMetrics display{};
    PortraitTicket portrait{};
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
struct Pending {Vertex vertex;ps2::scratch_revision::LaneSnapshot revision;ps2::scratch_revision::Snapshot packet;};
inline std::mutex mutex;
inline std::array<std::uint64_t,128> issued{};
// Keep only written lanes, in source offset order. Restaging a lane replaces
// its witness; the physical lane count still bounds each bank.
inline std::array<std::vector<Pending>,2> pending;
inline bool family_valid(Family f) {
    return f==Family::party || f==Family::encounter || f==Family::burst || f==Family::dialogue_advance ||
        f==Family::encounter_retired || portrait_dx(f);
}
constexpr bool whole_packet(Family f) {return portrait_dx(f) || f==Family::encounter_retired;}
inline bool valid(const Vertex &v,unsigned bytes) {
    const bool portrait=portrait_dx(v.family)!=0;
    const unsigned count=v.reserved/2;
    return !(v.offset&7u) && bytes>=8 && v.offset<=bytes-8 && v.owner &&
        (portrait ? v.reserved<=capacity && !(v.reserved&1) && v.portrait.invocation &&
                    v.portrait.portrait_count && v.portrait.portrait_count<count && v.portrait.ordinal<count &&
                    v.original==v.actual : v.portrait==PortraitTicket{} &&
                    (v.family==Family::encounter_retired ? (v.reserved>=1 && v.reserved<=3 && v.original==v.actual) : !v.reserved)) &&
        family_valid(v.family) && v.frame && v.epoch && ui_coordinates::valid(v.display);
}
inline bool same_owner(const Vertex &a,const Vertex &b) {
    return a.owner==b.owner && a.family==b.family && a.frame==b.frame && a.epoch==b.epoch && a.display==b.display;
}
inline bool same_sprite(const Vertex &a,const Vertex &b) {
    return same_owner(a,b) && (a.family!=Family::encounter_retired || (a.reserved==b.reserved && b.offset==a.offset+16)) &&
           (!portrait_dx(a.family) ||
           (a.portrait.invocation && a.reserved==b.reserved && a.portrait==b.portrait && b.offset==a.offset+16));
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
    if(offset>=2*bank_bytes || bytes>2*bank_bytes-offset){for(auto &bank:pending)bank.clear();return;}
    for(unsigned b=offset/bank_bytes;b<=(offset+bytes-1)/bank_bytes;++b)pending[b].clear();
}
inline void discard_pending() {discard_range(0,2*bank_bytes);}
inline bool has_staged(unsigned bank) {std::lock_guard lock(mutex);return !pending[bank].empty();}
inline void reset() {
    std::lock_guard lock(mutex);
    for(auto &bank:pending)bank.clear();
    issued={};
    auto value=epoch.load(std::memory_order_relaxed);
    if(value==UINT64_MAX){enabled.store(false);return;}
    epoch.store(value+1,std::memory_order_release);
}
// Called AFTER an authenticated original store. A byte-identical rewrite
// changes its lane revision and cannot resurrect this witness at DMA time.
inline bool stage(Vertex value, ps2::scratch_revision::Snapshot packet={}) {
    // A producer that owns a multi-sprite invocation supplies its birth
    // epoch. Never relabel its delayed stores after reset.
    if(!value.epoch)value.epoch=epoch.load(std::memory_order_acquire);
    if(!enabled.load(std::memory_order_acquire) || !valid(value,2*bank_bytes))return false;
    const auto revision=ps2::scratch_revision::snapshot64(value.offset);
    if(!ps2::scratch_revision::matches64(revision) || (whole_packet(value.family) &&
       (!ps2::scratch_revision::matches(packet) || (value.offset!=packet.offset+48 && value.offset!=packet.offset+64))))return false;
    std::lock_guard lock(mutex);
    if(value.epoch!=epoch.load(std::memory_order_relaxed) || !enabled.load(std::memory_order_relaxed))return false;
    auto &bank=pending[value.offset/bank_bytes];
    const auto slot=std::lower_bound(bank.begin(),bank.end(),value.offset,
        [](const Pending &item,unsigned offset){return item.vertex.offset<offset;});
    if(slot!=bank.end() && slot->vertex.offset==value.offset)*slot=Pending{value,revision,packet};
    else try {bank.insert(slot,Pending{value,revision,packet});}
         catch(const std::bad_alloc &) {bank.clear();return false;}
    return true;
}
// A DMA attempt consumes the bank's metadata, including every rejected entry.
inline void seal(unsigned offset,std::span<const std::uint8_t> bytes,Claims &out) {
    out.count=0;out.reserved=0;out.serial=0;
    if((offset!=0 && offset!=bank_bytes) || bytes.empty() || bytes.size()>bank_bytes || (bytes.size()&15))return;
    std::lock_guard lock(mutex);
    auto &bank=pending[offset/bank_bytes];
    if(next_serial==UINT64_MAX){bank.clear();return;}
    for(const auto &item:bank){
        const auto &v=item.vertex;
        if(!enabled.load(std::memory_order_acquire) || v.epoch!=epoch.load(std::memory_order_acquire) ||
           !ps2::scratch_revision::matches64(item.revision) || v.offset<offset || v.offset-offset+8>bytes.size())continue;
        if(whole_packet(v.family) && (!ps2::scratch_revision::matches(item.packet) ||
           item.packet.offset<offset || item.packet.offset-offset+80>bytes.size()))continue;
        std::uint64_t actual{};std::memcpy(&actual,bytes.data()+v.offset-offset,8);
        if(actual!=v.actual)continue;
        if(out.count==capacity){out.count=0;break;}
        out.vertices[out.count]=v;
        out.vertices[out.count++].offset-=offset;
    }
    bank.clear();
    // A group may span DMA banks; a sprite may not. Each 80-byte packet
    // and its endpoint revisions are checked above, and Walker only lends
    // matching endpoints to its second XYZ. The render owner, not DMA,
    // decides whether the full ordered invocation is still reversible.
    if(out.count){
        const auto free=std::find(issued.begin(),issued.end(),0);
        if(free==issued.end()){out.count=0;return;}
        out.serial=next_serial++;*free=out.serial;
    }
}
inline Claims seal(unsigned offset,std::span<const std::uint8_t> bytes) {
    Claims out{};seal(offset,bytes,out);return out;
}
inline void drop(const Claims &c) {
    if(!c.serial)return;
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
inline bool current(const Pair &p) {
    return enabled.load(std::memory_order_acquire) && same_sprite(p.first,p.second) &&
        p.first.epoch==epoch.load(std::memory_order_acquire);
}
// Window ownership is separate from proof of source identity. A party card
// combines source-over artwork with destination-dependent additive HP/MP
// strips. The window layer cannot composite those strips; lending it only
// the eligible artwork (or a prepared caption) splits one card over two
// targets. Keep the entire owner on the ordered original-target route.
// This scope exists only around the second XYZ or its native caption.
inline thread_local const Pair *active=nullptr;
// Separate scope because the portrait is an ordered scene primitive, never
// window HUD, even when this same packet walker authenticates its endpoints.
inline thread_local const Pair *active_portrait=nullptr;
class Scope {
    const Pair *previous_;
    const Pair *previous_portrait_;
public:
    explicit Scope(const Pair *p):previous_(active),previous_portrait_(active_portrait){
        if(p&&!current(*p))p=nullptr;
        active_portrait=p&&portrait_dx(p->first.family)?p:nullptr;
        active=p&&!active_portrait&&p->first.family!=Family::party&&p->first.family!=Family::encounter_retired?p:nullptr;
    }
    ~Scope(){active=previous_;active_portrait=previous_portrait_;}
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
        if(!a || !same_sprite(*a,*v))return {};
        return Pair{*a,*v};
    }
    std::optional<Pair> caption(const std::uint8_t *packet) const {
        if(!bytes_ || !claims_ || packet<bytes_)return {};
        const auto offset=unsigned(packet-bytes_);
        const auto *a=find(*claims_,offset+48),*b=find(*claims_,offset+64);
        if(!a || !b || !same_owner(*a,*b) || whole_packet(a->family))return {};
        std::uint64_t actual0{},actual1{};
        std::memcpy(&actual0,packet+48,8);std::memcpy(&actual1,packet+64,8);
        if(a->actual!=actual0 || b->actual!=actual1)return {};
        Pair p{*a,*b};return current(p)?std::optional<Pair>{p}:std::nullopt;
    }
    bool awaiting_retired() const noexcept {return first_ && first_->family==Family::encounter_retired;}
    void clear(){first_.reset();}
};
} // namespace at1::hud_packets

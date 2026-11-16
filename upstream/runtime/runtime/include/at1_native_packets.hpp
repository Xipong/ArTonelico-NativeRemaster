#pragma once
#include "at1_native_ui.hpp"
#include "ps2/scratch_revision.hpp"
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <type_traits>

namespace at1::native_packets {
// Host metadata is OUTSIDE the untouched guest packet, never hidden in NOP.
// This POD is copied by the existing EE->VU->render queues. No guest/host pointer
// or pending object lifetime is entrusted to a queued message.
struct Message { std::uint64_t token{}; std::array<std::uint8_t,80> packet{}; };
static_assert(sizeof(Message)==88 && std::is_trivially_copyable_v<Message>);
struct Pending { std::array<std::uint8_t,80> packet; ps2::scratch_revision::Snapshot revision; native_ui::Canvas canvas; };
struct Queued { Message message; native_ui::Canvas canvas; };
inline std::mutex mutex;
inline std::array<std::optional<Pending>,2> pending;
inline std::array<std::optional<Queued>,64> queued;
inline std::uint64_t next_token=1;
inline bool exhausted=false;
inline void discard_pending() { std::lock_guard lock(mutex); for(auto &p:pending)p.reset(); }
inline void reset() { std::lock_guard lock(mutex);for(auto &p:pending)p.reset();for(auto &q:queued)q.reset(); }
inline bool shape(std::span<const std::uint8_t,80> p) {
    std::array<std::uint64_t,3> h{};std::memcpy(h.data(),p.data(),24);
    return h[0]==0x8400000000008001ull && h[1]==0xf5353160ull && h[2]==0x156;
}
inline bool stage(unsigned offset,std::span<const std::uint8_t,80> packet,native_ui::Canvas canvas) {
    if((offset!=0 && offset!=8192) || !shape(packet) || !canvas.textured_state || !native_ui::valid(canvas))return false;
    const auto revision=ps2::scratch_revision::snapshot80(offset);
    if(!ps2::scratch_revision::matches(revision))return false;
    Pending item{{},revision,std::move(canvas)};std::memcpy(item.packet.data(),packet.data(),80);
    std::lock_guard lock(mutex);pending[offset/8192]=std::move(item);return true;
}
// EE DMA owner only, before original bytes enter transfer/queue machinery.
// Take once, including mismatches. A later identical rewrite cannot resurrect
// provenance: every scratchpad write advances a per-quadword revision.
inline bool seal(unsigned offset,std::span<const std::uint8_t,80> packet,Message &message) {
    if(offset!=0 && offset!=8192)return false;
    std::lock_guard lock(mutex);auto &slot=pending[offset/8192];if(!slot)return false;
    auto item=std::move(*slot);slot.reset();
    if(exhausted || !ps2::scratch_revision::matches(item.revision) ||
       !std::equal(packet.begin(),packet.end(),item.packet.begin()))return false;
    auto free=std::find_if(queued.begin(),queued.end(),[](const auto&q){return !q;});
    if(free==queued.end())return false; // bounded backpressure: original packet
    Message next{next_token,item.packet};
    if(next_token==std::numeric_limits<std::uint64_t>::max())exhausted=true;else ++next_token;
    *free=Queued{next,std::move(item.canvas)};message=next;return true;
}
inline bool take(std::uint64_t token,std::span<const std::uint8_t,80> packet,native_ui::Canvas &canvas) {
    if(!token)return false;
    std::lock_guard lock(mutex);
    for(auto&q:queued)if(q && q->message.token==token){
        auto item=std::move(*q);q.reset();
        if(!std::equal(packet.begin(),packet.end(),item.message.packet.begin()))return false;
        canvas=std::move(item.canvas);return true;
    }
    return false;
}
inline void drop(std::uint64_t token) {
    std::lock_guard lock(mutex);for(auto&q:queued)if(q&&q->message.token==token){q.reset();break;}
}
}

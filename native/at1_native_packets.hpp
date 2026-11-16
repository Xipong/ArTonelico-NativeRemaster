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
inline constexpr unsigned kBankBytes=8192;
struct Message {
    std::uint64_t token{};
    std::uint32_t qwc=5, caption_offset=0;
    std::array<std::uint8_t,kBankBytes> packet{};
};
static_assert(sizeof(Message)==8208 && std::is_trivially_copyable_v<Message>);
inline bool valid_message(const Message &m) {
    return m.qwc>=5 && m.qwc<=kBankBytes/16 && !(m.caption_offset&15) &&
        m.caption_offset<=m.qwc*16-80;
}
struct Pending { std::array<std::uint8_t,80> packet; ps2::scratch_revision::Snapshot revision; native_ui::Canvas canvas; };
struct Queued { std::uint64_t token; std::array<std::uint8_t,80> packet; native_ui::Canvas canvas; };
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
    if((offset>=2*kBankBytes || (offset&15) || offset%kBankBytes>kBankBytes-80) || !shape(packet) || !canvas.textured_state || !native_ui::valid(canvas))return false;
    const auto revision=ps2::scratch_revision::snapshot80(offset);
    if(!ps2::scratch_revision::matches(revision))return false;
    Pending item{{},revision,std::move(canvas)};std::memcpy(item.packet.data(),packet.data(),80);
    std::lock_guard lock(mutex);pending[offset/8192]=std::move(item);return true;
}
// EE DMA owner only, before original bytes enter transfer/queue machinery.
// Take once, including mismatches. A later identical rewrite cannot resurrect
// provenance: every scratchpad write advances a per-quadword revision.
inline bool seal(unsigned offset,std::span<const std::uint8_t> packet,Message &message) {
    if((offset!=0 && offset!=kBankBytes) || packet.size()<80 || packet.size()>kBankBytes || (packet.size()&15))return false;
    std::lock_guard lock(mutex);auto &slot=pending[offset/8192];if(!slot)return false;
    auto item=std::move(*slot);slot.reset();
    const unsigned caption=item.revision.offset-offset;
    if(exhausted || item.revision.offset<offset || caption>packet.size()-80 ||
       !ps2::scratch_revision::matches(item.revision) ||
       !std::equal(item.packet.begin(),item.packet.end(),packet.begin()+caption))return false;
    auto free=std::find_if(queued.begin(),queued.end(),[](const auto&q){return !q;});
    if(free==queued.end())return false; // bounded backpressure: original packet
    Message next{};next.token=next_token;next.qwc=unsigned(packet.size()/16);next.caption_offset=caption;
    std::copy(packet.begin(),packet.end(),next.packet.begin());
    if(next_token==std::numeric_limits<std::uint64_t>::max())exhausted=true;else ++next_token;
    *free=Queued{next.token,item.packet,std::move(item.canvas)};message=next;return true;
}
inline bool take(std::uint64_t token,std::span<const std::uint8_t,80> packet,native_ui::Canvas &canvas) {
    if(!token)return false;
    std::lock_guard lock(mutex);
    for(auto&q:queued)if(q && q->token==token){
        auto item=std::move(*q);q.reset();
        if(!std::equal(packet.begin(),packet.end(),item.packet.begin()))return false;
        canvas=std::move(item.canvas);return true;
    }
    return false;
}
inline void drop(std::uint64_t token) {
    std::lock_guard lock(mutex);for(auto&q:queued)if(q&&q->token==token){q.reset();break;}
}
}

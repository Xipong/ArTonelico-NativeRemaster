#pragma once
#include "at1_native_ui.hpp"
#include "at1_hud_packets.hpp"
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
inline constexpr unsigned kMaxClaims=64;
struct Claim { std::uint64_t token{}; std::uint32_t offset{}, reserved{}; };
struct Message {
    std::uint32_t qwc=5, claim_count=0;
    std::array<Claim,kMaxClaims> claims{};
    std::array<std::uint8_t,kBankBytes> packet{};
    hud_packets::Claims hud{};
};
static_assert(sizeof(Claim)==16 && std::is_trivially_copyable_v<Message>);
inline bool valid_message(const Message &m) {
    if(!m.qwc || m.qwc>kBankBytes/16 || (!m.claim_count&&!m.hud.count) || m.claim_count>kMaxClaims ||
       !hud_packets::valid(m.hud,m.qwc*16) || (m.claim_count&&m.qwc<5))return false;
    unsigned end=0;
    for(unsigned i=0;i<m.claim_count;++i){
        const auto &c=m.claims[i];
        if(!c.token || c.reserved || (c.offset&15) || c.offset<end || c.offset>m.qwc*16-80)return false;
        for(unsigned j=0;j<i;++j)if(m.claims[j].token==c.token)return false;
        end=c.offset+80;
    }
    return true;
}
struct Pending { std::array<std::uint8_t,80> packet; ps2::scratch_revision::Snapshot revision; native_ui::Canvas canvas; };
struct Queued { std::uint64_t token; std::array<std::uint8_t,80> packet; native_ui::Canvas canvas; };
inline std::mutex mutex;
inline std::array<std::array<std::optional<Pending>,kMaxClaims>,2> pending;
inline std::array<std::optional<Queued>,64> queued;
inline std::uint64_t next_token=1;
inline bool exhausted=false;
inline void discard_pending() { std::lock_guard lock(mutex); for(auto &bank:pending)for(auto &p:bank)p.reset();hud_packets::discard_pending(); }
inline void reset() { std::lock_guard lock(mutex);for(auto &bank:pending)for(auto &p:bank)p.reset();for(auto &q:queued)q.reset();hud_packets::reset(); }
inline bool shape(std::span<const std::uint8_t,80> p) {
    std::array<std::uint64_t,3> h{};std::memcpy(h.data(),p.data(),24);
    return h[0]==0x8400000000008001ull && h[1]==0xf5353160ull && h[2]==0x156;
}
inline bool stage(unsigned offset,std::span<const std::uint8_t,80> packet,native_ui::Canvas canvas) {
    if((offset>=2*kBankBytes || (offset&15) || offset%kBankBytes>kBankBytes-80) || !shape(packet) || !canvas.textured_state || !native_ui::valid(canvas))return false;
    const auto revision=ps2::scratch_revision::snapshot80(offset);
    if(!ps2::scratch_revision::matches(revision))return false;
    Pending item{{},revision,std::move(canvas)};std::memcpy(item.packet.data(),packet.data(),80);
    std::lock_guard lock(mutex);
    auto &bank=pending[offset/kBankBytes];
    std::optional<Pending> *free=nullptr;
    for(auto &slot:bank)if(slot && !ps2::scratch_revision::matches(slot->revision))slot.reset();
    for(auto &slot:bank){
        if(slot && slot->revision.offset==offset){slot=std::move(item);return true;}
        if(!slot && !free)free=&slot;
    }
    if(!free)return false;
    *free=std::move(item);return true;
}

// EE DMA owner only, before original bytes enter transfer/queue machinery.
// Take once, including mismatches. A later identical rewrite cannot resurrect
// provenance: every scratchpad write advances a per-quadword revision.
inline bool seal(unsigned offset,std::span<const std::uint8_t> packet,Message &message) {
    if((offset!=0 && offset!=kBankBytes) || packet.empty() || packet.size()>kBankBytes || (packet.size()&15))return false;
    auto hud=hud_packets::seal(offset,packet);
    std::lock_guard lock(mutex);
    auto &bank=pending[offset/kBankBytes];
    // Move the complete bank out first: every attempt is terminal, including
    // exhaustion, capacity refusal and an absent/changed source packet.
    auto items=std::move(bank);for(auto &slot:bank)slot.reset();
    std::array<Pending*,kMaxClaims> sorted{};unsigned count=0;
    for(auto &slot:items)if(slot){
        auto &item=*slot;
        if(item.revision.offset<offset)continue;
        const unsigned caption=item.revision.offset-offset;
        if(packet.size()<80 || caption>packet.size()-80 || !ps2::scratch_revision::matches(item.revision) ||
           !std::equal(item.packet.begin(),item.packet.end(),packet.begin()+caption))continue;
        sorted[count++]=&item;
    }
    std::sort(sorted.begin(),sorted.begin()+count,[](const auto*a,const auto*b){return a->revision.offset<b->revision.offset;});
    Message next{};next.qwc=unsigned(packet.size()/16);next.hud=std::move(hud);unsigned end=0;
    for(unsigned i=0;i<count && !exhausted;++i){
        auto &item=*sorted[i];const unsigned caption=item.revision.offset-offset;
        if(caption<end)continue;
        auto free=std::find_if(queued.begin(),queued.end(),[](const auto&q){return !q;});
        if(free==queued.end())break;
        const auto token=next_token;
        if(next_token==std::numeric_limits<std::uint64_t>::max())exhausted=true;else ++next_token;
        *free=Queued{token,item.packet,std::move(item.canvas)};
        next.claims[next.claim_count++]={token,caption,0};end=caption+80;
    }
    if(!next.claim_count&&!next.hud.count)return false;
    std::copy(packet.begin(),packet.end(),next.packet.begin());message=next;return true;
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
inline void drop_message(const Message &message) {
    hud_packets::drop(message.hud);
    std::lock_guard lock(mutex);
    const auto n=std::min<unsigned>(message.claim_count,kMaxClaims);
    for(unsigned i=0;i<n;++i)for(auto &q:queued)
        if(q && q->token==message.claims[i].token){q.reset();break;}
}

}

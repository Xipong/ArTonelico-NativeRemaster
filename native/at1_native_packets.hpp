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
// Bounded workspace for sealing and consuming a packet. Only the live prefixes
// are copied through the EE->VU->render queues, never pointers or pending work.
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
struct WireClaims {
    std::uint32_t captions, vertices;
    std::uint64_t serial;
};
static_assert(sizeof(WireClaims)==16);
using WireBuffer=std::array<std::uint8_t,kBankBytes+sizeof(WireClaims)+
    kMaxClaims*sizeof(Claim)+hud_packets::capacity*sizeof(hud_packets::Vertex)>;

// The queue header carries qwc. Put the original GIF bytes first so a reader
// can still deliver the full bounded stream if the metadata framing is refused.
inline std::span<const std::uint8_t> original_bytes(unsigned qwc,std::span<const std::uint8_t> wire) {
    if(!qwc || qwc>kBankBytes/16 || wire.size()<qwc*16)return {};
    return wire.first(qwc*16);
}
// Caller validates the message before publishing. No unfilled capacity travels.
inline std::span<const std::uint8_t> encode(const Message &m,WireBuffer &storage) {
    const WireClaims claims{m.claim_count,m.hud.count,m.hud.serial};
    auto *dst=storage.data();
    const auto append=[&](const void *src,std::size_t bytes){std::memcpy(dst,src,bytes);dst+=bytes;};
    append(m.packet.data(),m.qwc*16);
    append(&claims,sizeof claims);
    append(m.claims.data(),claims.captions*sizeof(Claim));
    append(m.hud.vertices.data(),claims.vertices*sizeof(hud_packets::Vertex));
    return {storage.data(),dst};
}
inline bool decode(unsigned qwc,std::span<const std::uint8_t> wire,Message &m) {
    const auto packet=original_bytes(qwc,wire);
    if(packet.empty())return false;
    auto trailer=wire.subspan(packet.size());
    WireClaims claims;
    if(trailer.size()<sizeof claims)return false;
    std::memcpy(&claims,trailer.data(),sizeof claims);
    if(claims.captions>kMaxClaims || claims.vertices>hud_packets::capacity)return false;
    const auto caption_bytes=claims.captions*sizeof(Claim), vertex_bytes=claims.vertices*sizeof(hud_packets::Vertex);
    trailer=trailer.subspan(sizeof claims);
    if(trailer.size()!=caption_bytes+vertex_bytes)return false;
    m.qwc=qwc;m.claim_count=claims.captions;
    m.hud.count=claims.vertices;m.hud.reserved=0;m.hud.serial=claims.serial;
    std::memcpy(m.packet.data(),packet.data(),packet.size());
    std::memcpy(m.claims.data(),trailer.data(),caption_bytes);
    std::memcpy(m.hud.vertices.data(),trailer.data()+caption_bytes,vertex_bytes);
    return true;
}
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
inline std::array<std::vector<Pending>,2> pending;
inline std::array<std::optional<Queued>,64> queued;
inline std::uint64_t next_token=1;
inline bool exhausted=false;
inline void discard_pending() { std::lock_guard lock(mutex);for(auto &bank:pending)bank.clear();hud_packets::discard_pending(); }
inline void reset() { std::lock_guard lock(mutex);for(auto &bank:pending)bank.clear();for(auto &q:queued)q.reset();hud_packets::reset(); }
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
    std::erase_if(bank,[](const Pending &p){return !ps2::scratch_revision::matches(p.revision);});
    const auto slot=std::lower_bound(bank.begin(),bank.end(),offset,
        [](const Pending &p,unsigned at){return p.revision.offset<at;});
    if(slot!=bank.end() && slot->revision.offset==offset){*slot=std::move(item);return true;}
    if(bank.size()==kMaxClaims)return false;
    try {bank.insert(slot,std::move(item));}
    catch(const std::bad_alloc &) {return false;}
    return true;
}

// Staging and sealing share the EE owner. Other threads may invalidate but
// cannot add staged claims between this empty check and the ordinary DMA path.
inline bool has_staged(unsigned offset) {
    if(offset!=0 && offset!=kBankBytes)return false;
    const auto index=offset/kBankBytes;
    {
        std::lock_guard lock(mutex);
        if(!pending[index].empty())return true;
    }
    return hud_packets::has_staged(index);
}
// EE DMA owner only, before original bytes enter transfer/queue machinery.
// Take once, including mismatches. A later identical rewrite cannot resurrect
// provenance: every scratchpad write advances a per-quadword revision.
inline bool seal(unsigned offset,std::span<const std::uint8_t> packet,Message &message) {
    if((offset!=0 && offset!=kBankBytes) || packet.empty() || packet.size()>kBankBytes || (packet.size()&15))return false;
    hud_packets::seal(offset,packet,message.hud);
    std::lock_guard lock(mutex);
    auto &bank=pending[offset/kBankBytes];
    message.claim_count=0;
    // Each bank is already in source order. Every attempt is terminal, even
    // on a full registry, unsupported overlap or changed source packet.
    unsigned end=0;
    for(auto &item:bank){
        if(exhausted)break;
        const unsigned caption=item.revision.offset-offset;
        if(caption<end || packet.size()<80 || caption>packet.size()-80 || !ps2::scratch_revision::matches(item.revision) ||
           !std::equal(item.packet.begin(),item.packet.end(),packet.begin()+caption))continue;
        auto free=std::find_if(queued.begin(),queued.end(),[](const auto&q){return !q;});
        if(free==queued.end())break;
        const auto token=next_token;
        if(next_token==std::numeric_limits<std::uint64_t>::max())exhausted=true;else ++next_token;
        *free=Queued{token,item.packet,std::move(item.canvas)};
        message.claims[message.claim_count++]={token,caption,0};end=caption+80;
    }
    bank.clear();
    if(!message.claim_count&&!message.hud.count)return false;
    message.qwc=unsigned(packet.size()/16);
    std::copy(packet.begin(),packet.end(),message.packet.begin());return true;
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
    if(!message.claim_count)return;
    std::lock_guard lock(mutex);
    const auto n=std::min<unsigned>(message.claim_count,kMaxClaims);
    for(unsigned i=0;i<n;++i)for(auto &q:queued)
        if(q && q->token==message.claims[i].token){q.reset();break;}
}

}

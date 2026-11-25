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
struct Claim { std::uint64_t token{}; std::uint32_t offset{}, qwc{}; };
struct Message {
    std::uint32_t qwc=5, claim_count=0;
    std::array<Claim,kMaxClaims> claims{};
    std::array<std::uint8_t,kBankBytes> packet{};
    hud_packets::Claims hud{};
};
static_assert(sizeof(Claim)==16 && std::is_trivially_copyable_v<Message>);
struct WireClaims {
    std::uint32_t packets, vertices;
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
    append(m.claims.data(),claims.packets*sizeof(Claim));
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
    if(claims.packets>kMaxClaims || claims.vertices>hud_packets::capacity)return false;
    const auto claim_bytes=claims.packets*sizeof(Claim), vertex_bytes=claims.vertices*sizeof(hud_packets::Vertex);
    trailer=trailer.subspan(sizeof claims);
    if(trailer.size()!=claim_bytes+vertex_bytes)return false;
    m.qwc=qwc;m.claim_count=claims.packets;
    m.hud.count=claims.vertices;m.hud.reserved=0;m.hud.serial=claims.serial;
    std::memcpy(m.packet.data(),packet.data(),packet.size());
    std::memcpy(m.claims.data(),trailer.data(),claim_bytes);
    std::memcpy(m.hud.vertices.data(),trailer.data()+claim_bytes,vertex_bytes);
    return true;
}
inline bool valid_message(const Message &m) {
    if(!m.qwc || m.qwc>kBankBytes/16 || (!m.claim_count&&!m.hud.count) || m.claim_count>kMaxClaims ||
       !hud_packets::valid(m.hud,m.qwc*16))return false;
    unsigned end=0;
    for(unsigned i=0;i<m.claim_count;++i){
        const auto &c=m.claims[i];
        if(!c.token || c.qwc<3 || c.qwc>m.qwc || (c.offset&15) || c.offset<end ||
           c.offset>(m.qwc-c.qwc)*16)return false;
        for(unsigned j=0;j<i;++j)if(m.claims[j].token==c.token)return false;
        end=c.offset+c.qwc*16;
    }
    return true;
}
struct Pending {
    unsigned offset;
    std::vector<std::uint8_t> packet;
    std::vector<ps2::scratch_revision::LaneSnapshot> revisions;
    native_ui::Canvas canvas;
    bool current() const {
        return std::all_of(revisions.begin(),revisions.end(),ps2::scratch_revision::matches64);
    }
};
struct Queued { std::uint64_t token; std::vector<std::uint8_t> packet; native_ui::Canvas canvas; };
inline std::mutex mutex;
inline std::array<std::vector<Pending>,2> pending;
inline std::array<std::optional<Queued>,64> queued;
inline std::uint64_t next_token=1;
inline bool exhausted=false;
inline void discard_pending() { std::lock_guard lock(mutex);for(auto &bank:pending)bank.clear();hud_packets::discard_pending(); }
inline void reset() { std::lock_guard lock(mutex);for(auto &bank:pending)bank.clear();for(auto &q:queued)q.reset();hud_packets::reset(); }
inline constexpr std::uint64_t caption_regs=0xf5353160ull;
inline unsigned packet_qwc(std::uint64_t tag,std::uint64_t regs) {
    if(tag==0x8400000000008001ull && regs==caption_regs)return 5;
    constexpr auto sprite_tag=(1ull<<15)|(1ull<<58)|(4ull<<60);
    const auto spans=unsigned(tag&0x7fffu);
    if(regs==0x5510 && (tag&~0x7fffull)==sprite_tag && spans && spans<=255)
        return 1+2*spans;
    return 0;
}
inline bool stage(unsigned offset,std::span<const std::uint8_t> packet,native_ui::Canvas canvas) {
    if(offset>=2*kBankBytes || (offset&15) || packet.size()<48 ||
       packet.size()>kBankBytes-offset%kBankBytes || (packet.size()&15) ||
       !native_ui::valid(canvas))return false;
    std::array<std::uint64_t,3> h{};std::memcpy(h.data(),packet.data(),24);
    if(packet_qwc(h[0],h[1])*16!=packet.size())return false;
    if(canvas.sprite_state) {
        const auto &t=canvas.sprite_tail;
        if(h[1]!=0x5510 || t.spans!=(h[0]&0x7fffu))return false;
        const auto xyz=[&](unsigned x,unsigned y){
            return std::uint64_t(x+1728*16)|(std::uint64_t(y+1824*16)<<16)|(std::uint64_t(t.depth)<<32);
        };
        const auto color=0xffffffull|(std::uint64_t(t.opacity)<<24);
        for(unsigned i=0;i<t.spans;++i){
            std::array<std::uint64_t,4> run;
            std::memcpy(run.data(),packet.data()+16+32*i,32);
            if(run[0]!=0x146 || run[1]!=color)return false;
            if(i+1==t.spans && (run[2]!=xyz(t.x0,t.y0) || run[3]!=xyz(t.x1,t.y1)))return false;
        }
    } else if(!canvas.textured_state || h[1]!=caption_regs || h[2]!=0x156) return false;

    try {
        Pending item{offset,{packet.begin(),packet.end()},{},std::move(canvas)};
        item.revisions.reserve(packet.size()/8);
        for(unsigned bytes=0;bytes<packet.size();bytes+=8)
            item.revisions.push_back(ps2::scratch_revision::snapshot64(offset+bytes));
        if(!item.current())return false;
        std::lock_guard lock(mutex);
        auto &bank=pending[offset/kBankBytes];
        std::erase_if(bank,[](const Pending &p){return !p.current();});
        const auto slot=std::lower_bound(bank.begin(),bank.end(),offset,
            [](const Pending &p,unsigned at){return p.offset<at;});
        if(slot!=bank.end() && slot->offset==offset){*slot=std::move(item);return true;}
        if(bank.size()==kMaxClaims)return false;
        bank.insert(slot,std::move(item));
        return true;
    } catch(const std::bad_alloc &) {return false;}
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
        const unsigned at=item.offset-offset, bytes=unsigned(item.packet.size());
        if(at<end || bytes>packet.size() || at>packet.size()-bytes || !item.current() ||
           !std::equal(item.packet.begin(),item.packet.end(),packet.begin()+at))continue;
        auto free=std::find_if(queued.begin(),queued.end(),[](const auto&q){return !q;});
        if(free==queued.end())break;
        const auto token=next_token;
        if(next_token==std::numeric_limits<std::uint64_t>::max())exhausted=true;else ++next_token;
        *free=Queued{token,std::move(item.packet),std::move(item.canvas)};
        message.claims[message.claim_count++]={token,at,bytes/16};end=at+bytes;
    }
    bank.clear();
    if(!message.claim_count&&!message.hud.count)return false;
    message.qwc=unsigned(packet.size()/16);
    std::copy(packet.begin(),packet.end(),message.packet.begin());return true;
}

inline bool take(std::uint64_t token,std::span<const std::uint8_t> packet,native_ui::Canvas &canvas) {
    if(!token)return false;
    std::lock_guard lock(mutex);
    for(auto&q:queued)if(q && q->token==token){
        auto item=std::move(*q);q.reset();
        if(!std::equal(packet.begin(),packet.end(),item.packet.begin(),item.packet.end()))return false;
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

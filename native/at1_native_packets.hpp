#pragma once
#include "at1_native_ui.hpp"
#include "at1_hud_packets.hpp"
#include "at1_texture_packets.hpp"
#include "ps2/scratch_revision.hpp"
#include <bit>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>

namespace at1::hse_sprite {
inline constexpr unsigned qwords=7, bytes=qwords*16;
inline constexpr std::uint64_t tag=0x60bb400000008001ull, regs=0xffffffffff434316ull;
inline constexpr std::uint64_t tex0=0x20158785dd30b0c0ull;
struct Endpoint {
    std::uint16_t x{}, y{}, u{}, v{};
    std::uint32_t z{};
    std::uint8_t fog{};
};
struct Sprite {
    std::uint32_t rgba{};
    std::array<Endpoint,2> endpoints{};
};
template<class T> inline T word(const std::uint8_t *p) {
    T value;
    std::memcpy(&value,p,sizeof value);
    return value;
}
inline std::optional<Sprite> decode(std::span<const std::uint8_t> packet) {
    if (packet.size()!=bytes || word<std::uint64_t>(packet.data())!=tag ||
        word<std::uint64_t>(packet.data()+8)!=regs || word<std::uint64_t>(packet.data()+16)!=tex0) return {};
    Sprite sprite;
    const auto w=[&](unsigned i){return word<std::uint32_t>(packet.data()+4*i);};
    for (unsigned i=0;i<4;++i) sprite.rgba|=(w(8+i)&255u)<<(8*i);
    for (unsigned i=0;i<2;++i) {
        const unsigned p=12+8*i;
        if (w(p+7)&0x8000u) return {};
        sprite.endpoints[i]={std::uint16_t(w(p+4)),std::uint16_t(w(p+5)),
            std::uint16_t(w(p)&0x3fffu),std::uint16_t(w(p+1)&0x3fffu),
            (w(p+6)>>4)&0xffffffu,std::uint8_t(w(p+7)>>4)};
        if (sprite.endpoints[i].z!=0xffffffu || sprite.endpoints[i].fog!=255) return {};
    }
    const auto &a=sprite.endpoints[0],&b=sprite.endpoints[1];
    if (a.x>=b.x || a.y>=b.y) return {};
    return sprite;
}
} // namespace at1::hse_sprite

namespace at1::native_packets {
// Host metadata is OUTSIDE the untouched guest packet, never hidden in NOP.
// The packet view is borrowed only for the synchronous seal, transfer or
// render call. The queues own bytes and metadata, never the view or scratchpad.
inline constexpr unsigned kBankBytes=8192;
inline constexpr unsigned kMaxClaims=64;
// A typed operation is identified by its wire tag, never by a C++ sizeof.
// The queue owns both this header and its bounded payload. Logical bytes name
// the source GIF interval, not the compact payload's representation size.
enum class OperationKind : std::uint32_t { coverage=1, hse_sprite=2 };
struct OperationHeader {
    std::uint32_t magic=0x31504f41u; // AOP1
    OperationKind kind{};
    std::uint32_t payload_bytes{}, logical_bytes{};
};
static_assert(sizeof(OperationHeader)==16 && std::is_trivially_copyable_v<OperationHeader>);

struct Claim { std::uint64_t token{}; std::uint32_t offset{}, qwc{}; };
// Coordinates remain at their original logical GIF positions. One
// complete typed span replaces seven packed qwords with six value words.
inline constexpr unsigned kCompactPath3=3u|(1u<<16);
struct CompactHse {
    std::uint32_t offset{}, rgba{};
    std::array<std::uint32_t,2> xy{}, uv{};
};
static_assert(sizeof(CompactHse)==24 && std::is_trivially_copyable_v<CompactHse>);
inline CompactHse compact_hse(unsigned offset,const hse_sprite::Sprite &sprite) {
    CompactHse span{offset,sprite.rgba};
    for (unsigned j=0;j<2;++j) {
        const auto &p=sprite.endpoints[j];
        span.xy[j]=p.x|(std::uint32_t(p.y)<<16);
        span.uv[j]=p.u|(std::uint32_t(p.v)<<16);
    }
    return span;
}
inline hse_sprite::Sprite expand_hse(const CompactHse &span) {
    hse_sprite::Sprite sprite;
    sprite.rgba=span.rgba;
    for (unsigned j=0;j<2;++j)
        sprite.endpoints[j]={std::uint16_t(span.xy[j]),std::uint16_t(span.xy[j]>>16),
            std::uint16_t(span.uv[j]),std::uint16_t(span.uv[j]>>16),0xffffffu,255};
    return sprite;
}
struct Message {
    std::uint32_t qwc=0, claim_count=0;
    std::array<Claim,kMaxClaims> claims{};
    std::span<const std::uint8_t> packet;
    hud_packets::Claims hud{};
    texture_packets::Claims textures{};
    unsigned hse_count{};
    std::array<CompactHse,2> hse{};
};
static_assert(sizeof(Claim)==16 && std::is_trivially_copyable_v<Message>);
struct WireClaims {
    std::uint32_t packets, vertices;
    std::uint64_t serial;
    std::uint32_t textures,reserved;
    std::uint64_t texture_epoch;
};
static_assert(sizeof(WireClaims)==32);
inline constexpr auto kTrailerBytes=sizeof(WireClaims)+kMaxClaims*sizeof(Claim)+
    hud_packets::capacity*sizeof(hud_packets::Vertex)+texture_packets::capacity*sizeof(texture_packets::Binding);
using TrailerBuffer=std::array<std::uint8_t,kTrailerBytes>;
using WireBuffer=std::array<std::uint8_t,kBankBytes+kTrailerBytes>;

// The queue header carries qwc. Put the original GIF bytes first so a reader
// can still deliver the full bounded stream if the metadata framing is refused.
inline std::span<const std::uint8_t> original_bytes(unsigned qwc,std::span<const std::uint8_t> wire) {
    if(!qwc || qwc>kBankBytes/16 || wire.size()<qwc*16)return {};
    return wire.first(qwc*16);
}
inline std::uint8_t *append_metadata(const Message &m,std::uint8_t *dst) {
    const auto append=[&](const void *src,std::size_t bytes){std::memcpy(dst,src,bytes);dst+=bytes;};
    const WireClaims claims{m.claim_count,m.hud.count,m.hud.serial,m.textures.count,0,m.textures.epoch};
    append(&claims,sizeof claims);
    append(m.claims.data(),claims.packets*sizeof(Claim));
    append(m.hud.vertices.data(),claims.vertices*sizeof(hud_packets::Vertex));
    append(m.textures.bindings.data(),claims.textures*sizeof(texture_packets::Binding));
    return dst;
}
// Caller validates the message before publishing. No unfilled capacity travels.
inline std::span<const std::uint8_t> encode_metadata(const Message &m,TrailerBuffer &storage) {
    return {storage.data(),append_metadata(m,storage.data())};
}
inline bool decode_metadata(unsigned qwc,std::span<const std::uint8_t> trailer,Message &m) {
    WireClaims claims;
    if(trailer.size()<sizeof claims)return false;
    std::memcpy(&claims,trailer.data(),sizeof claims);
    if(claims.packets>kMaxClaims || claims.vertices>hud_packets::capacity ||
       claims.textures>texture_packets::capacity || claims.reserved)return false;
    const auto claim_bytes=claims.packets*sizeof(Claim), vertex_bytes=claims.vertices*sizeof(hud_packets::Vertex);
    const auto texture_bytes=claims.textures*sizeof(texture_packets::Binding);
    trailer=trailer.subspan(sizeof claims);
    if(trailer.size()!=claim_bytes+vertex_bytes+texture_bytes)return false;
    m.qwc=qwc;m.claim_count=claims.packets;
    m.hud.count=claims.vertices;m.hud.reserved=0;m.hud.serial=claims.serial;
    m.textures.count=claims.textures;m.textures.reserved=0;m.textures.epoch=claims.texture_epoch;
    std::memcpy(m.claims.data(),trailer.data(),claim_bytes);
    std::memcpy(m.hud.vertices.data(),trailer.data()+claim_bytes,vertex_bytes);
    std::memcpy(m.textures.bindings.data(),trailer.data()+claim_bytes+vertex_bytes,texture_bytes);
    return true;
}
inline bool decode(unsigned qwc,std::span<const std::uint8_t> wire,Message &m) {
    const auto packet=original_bytes(qwc,wire);
    if (packet.empty() || !decode_metadata(qwc,wire.subspan(packet.size()),m)) return false;
    m.hse_count=0;
    m.packet=packet;
    return true;
}
inline bool valid_message(const Message &m) {
    if(!m.qwc || m.qwc>kBankBytes/16 || m.packet.size()!=m.qwc*16 ||
       (!m.claim_count&&!m.hud.count&&!m.hse_count&&!m.textures.count) || m.claim_count>kMaxClaims ||
       !hud_packets::valid(m.hud,m.qwc*16) || !texture_packets::valid(m.textures,m.qwc*16))return false;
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
struct OwnedPacket {
    std::unique_ptr<std::uint64_t[]> words;
    unsigned size;
    std::span<const std::uint8_t> bytes() const {
        return {reinterpret_cast<const std::uint8_t *>(words.get()),size};
    }
};
inline OwnedPacket copy_packet(std::span<const std::uint8_t> bytes,bool save_revisions=false) {
    auto words=std::make_unique_for_overwrite<std::uint64_t[]>(bytes.size()/8*(1+unsigned(save_revisions)));
    std::memcpy(words.get(),bytes.data(),bytes.size());
    return {std::move(words),unsigned(bytes.size())};
}
struct Pending {
    unsigned offset;
    OwnedPacket packet;
    std::uint64_t epoch{};
    native_ui::Canvas canvas;
    std::span<std::uint64_t> revisions() {
        const auto count=packet.size/8;
        return {packet.words.get()+count,count};
    }
    bool current() const {
        const auto count=packet.size/8;
        return ps2::scratch_revision::matches_lanes(offset,epoch,{packet.words.get()+count,count});
    }
};
struct Queued {
    std::uint64_t token;
    OwnedPacket packet;
    native_ui::Canvas canvas;
    std::optional<hse_sprite::Sprite> hse{};
};
struct HsePending {
    unsigned offset{};
    std::array<std::uint8_t,hse_sprite::bytes> packet{};
    std::array<std::uint64_t,hse_sprite::bytes/8> revisions{};
    std::uint64_t epoch{};
    hse_sprite::Sprite sprite{};
    bool current() const {return ps2::scratch_revision::matches_lanes(offset,epoch,revisions);}
};
inline std::mutex mutex;
inline std::array<std::vector<Pending>,2> pending;
inline std::array<std::array<std::optional<HsePending>,2>,2> pending_hse;
inline std::atomic<unsigned> staged_banks{}, hse_banks{};
inline std::array<std::optional<Queued>,64> queued;
inline std::uint64_t occupied_slots=0;
inline std::uint64_t next_token=1;
inline bool exhausted=false;

// A token's low six bits select its slot. The full token is unique and is
// required to retire that slot after queue reuse.
inline std::uint64_t reserve_token() {
    if (exhausted || occupied_slots==UINT64_MAX) return 0;
    const auto advance=unsigned(std::countr_zero(std::rotr(~occupied_slots,int(next_token&63u))));
    if (advance>UINT64_MAX-next_token) {exhausted=true;return 0;}
    const auto token=next_token+advance;
    if (token==UINT64_MAX) exhausted=true;
    else next_token=token+1;
    occupied_slots|=1ull<<(token&63u);
    return token;
}
inline std::optional<Queued> *find_queued(std::uint64_t token) {
    auto &slot=queued[token&63u];
    return slot && slot->token==token ? &slot : nullptr;
}
inline void release_queued(std::uint64_t token) {
    if (auto *slot=find_queued(token)) {
        slot->reset();
        occupied_slots&=~(1ull<<(token&63u));
    }
}
inline void discard_pending() {
    std::lock_guard lock(mutex);
    for (auto &bank:pending) bank.clear();
    pending_hse={};
    staged_banks.store(0,std::memory_order_release);
    hse_banks.store(0,std::memory_order_release);
    hud_packets::discard_pending();
    texture_packets::reset();
}
inline void reset() {
    std::lock_guard lock(mutex);
    for (auto &bank:pending) bank.clear();
    pending_hse={};
    staged_banks.store(0,std::memory_order_release);
    hse_banks.store(0,std::memory_order_release);
    for (auto &q:queued) q.reset();
    occupied_slots=0;
    hud_packets::reset();
    texture_packets::reset();
}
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
        Pending item{offset,copy_packet(packet,true),0,std::move(canvas)};
        item.epoch=ps2::scratch_revision::snapshot_lanes(offset,item.revisions());
        if (!item.epoch) return false;
        std::lock_guard lock(mutex);
        const auto index=offset/kBankBytes;
        auto &bank=pending[index];
        const auto by_offset=[](const Pending &p,unsigned at){return p.offset<at;};
        auto slot=std::lower_bound(bank.begin(),bank.end(),offset,by_offset);
        if (slot!=bank.end() && slot->offset==offset) {*slot=std::move(item);return true;}
        if (bank.size()==kMaxClaims) {
            std::erase_if(bank,[](const Pending &p){return !p.current();});
            if (bank.size()==kMaxClaims) return false;
            if (bank.empty()) staged_banks.fetch_and(~(1u<<index),std::memory_order_release);
            slot=std::lower_bound(bank.begin(),bank.end(),offset,by_offset);
        }
        const bool was_empty=bank.empty();
        bank.insert(slot,std::move(item));
        if (was_empty) staged_banks.fetch_or(1u<<index,std::memory_order_release);
        return true;
    } catch(const std::bad_alloc &) {return false;}
}

// Staging and sealing share the EE owner. Other threads may invalidate but
// cannot add staged claims between this empty check and the ordinary DMA path.
inline bool has_staged(unsigned offset) {
    if(offset!=0 && offset!=kBankBytes)return false;
    const auto index=offset/kBankBytes;
    return (staged_banks.load(std::memory_order_acquire)&(1u<<index)) || hud_packets::has_staged(index) ||
        texture_packets::has_staged(index);
}
inline bool overlaps_pending(unsigned offset,unsigned bytes) {
    if (offset>=2*kBankBytes || !bytes || bytes>kBankBytes-offset%kBankBytes) return false;
    const auto index=offset/kBankBytes;
    if (staged_banks.load(std::memory_order_acquire)&(1u<<index)) {
        std::lock_guard lock(mutex);
        if (std::ranges::any_of(pending[index],[&](const Pending &item) {
            return item.offset<offset+bytes && offset<item.offset+item.packet.size && item.current();
        })) return true;
    }
    return hud_packets::overlaps_pending(offset,bytes) || texture_packets::overlaps_pending(offset,bytes);
}
inline bool valid_hse_spans(unsigned qwc,std::span<const CompactHse> spans);
// EE DMA owner only, before original bytes enter transfer/queue machinery.
// Take once, including mismatches. A later identical rewrite cannot resurrect
// provenance: every scratchpad write advances a per-quadword revision.
inline bool seal(unsigned offset,std::span<const std::uint8_t> packet,Message &message) {
    if((offset!=0 && offset!=kBankBytes) || packet.empty() || packet.size()>kBankBytes || (packet.size()&15))return false;
    if (message.hse_count>message.hse.size()) return false;
    const auto spans=std::span(message.hse).first(message.hse_count);
    const auto qwc=unsigned(packet.size()/16);
    if (!valid_hse_spans(qwc,spans)) return false;
    // Deferred HSE lanes are holes in physical scratch. Only their owned
    // typed values may be inspected, so no ordinary claim may overlap one.
    for (const auto &span:spans)
        if (overlaps_pending(offset+span.offset,hse_sprite::bytes)) return false;
    hud_packets::seal(offset,packet,message.hud);
    texture_packets::seal(offset,packet,message.textures);
    message.claim_count=0;
    const auto index=offset/kBankBytes;
    if (staged_banks.load(std::memory_order_acquire)&(1u<<index)) {
        std::lock_guard lock(mutex);
        auto &bank=pending[index];
        // Every attempt is terminal. Publish only complete claims in source order.
        unsigned end=0;
        for (auto &item:bank) {
            if (exhausted) break;
            const unsigned at=item.offset-offset, bytes=item.packet.size;
            if (at<end || bytes>packet.size() || at>packet.size()-bytes || !item.current() ||
                !std::ranges::equal(item.packet.bytes(),packet.subspan(at,bytes))) continue;
            const auto token=reserve_token();
            if (!token) break;
            queued[token&63u]=Queued{token,std::move(item.packet),std::move(item.canvas)};
            message.claims[message.claim_count++]={token,at,bytes/16};
            end=at+bytes;
        }
        bank.clear();
        staged_banks.fetch_and(~(1u<<index),std::memory_order_release);
    }
    if (!message.claim_count && !message.hud.count && !message.textures.count && spans.empty()) return false;
    message.qwc=qwc;
    message.packet=packet;
    return true;
}

inline void stage_hse(unsigned offset,std::span<const std::uint8_t> packet) {
    if (offset>=2*kBankBytes || (offset&15u) || offset%kBankBytes>kBankBytes-hse_sprite::bytes) return;
    const auto sprite=hse_sprite::decode(packet);
    if (!sprite) return;
    std::lock_guard lock(mutex);
    auto &bank=pending_hse[offset/kBankBytes];
    for (auto &slot:bank)
        if (slot && (slot->offset==offset || !slot->current()))
            slot.reset();
    const auto slot=std::ranges::find_if(bank,[](const auto &item){return !item;});
    if (slot==bank.end()) return;
    auto &value=slot->emplace();
    value.offset=offset;
    value.sprite=*sprite;
    std::memcpy(value.packet.data(),packet.data(),packet.size());
    value.epoch=ps2::scratch_revision::snapshot_lanes(offset,value.revisions);
    hse_banks.fetch_or(1u<<(offset/kBankBytes),std::memory_order_release);
}

// A pending effect is never enough to select kGifNative. Only attach to
// an already selected native bank and retire the source on each attempt.
inline void finish_hse_bank(unsigned offset,Message *message) {
    if (offset!=0 && offset!=kBankBytes) return;
    const unsigned bit=1u<<(offset/kBankBytes);
    if (!(hse_banks.load(std::memory_order_acquire)&bit)) return;
    std::lock_guard lock(mutex);
    auto &bank=pending_hse[offset/kBankBytes];
    for (const auto &entry:bank) {
        if (!entry || !message || exhausted || message->claim_count==kMaxClaims) continue;
        const auto &item=*entry;
        const auto at=item.offset-offset, end=at+hse_sprite::bytes;
        if (end>message->qwc*16 || !item.current() ||
            std::memcmp(item.packet.data(),message->packet.data()+at,hse_sprite::bytes)) continue;
        auto *first=message->claims.data(),*last=first+message->claim_count;
        auto *pos=std::ranges::lower_bound(first,last,at,{},&Claim::offset);
        if ((pos!=last && pos->offset<end) ||
            (pos!=first && (pos-1)->offset+(pos-1)->qwc*16>at)) continue;
        if (occupied_slots==UINT64_MAX) break;
        try {
            auto packet=copy_packet(item.packet);
            const auto token=reserve_token();
            if (!token) break;
            queued[token&63u]=Queued{token,std::move(packet),{},item.sprite};
            std::move_backward(pos,last,last+1);
            *pos={token,at,hse_sprite::qwords};
            ++message->claim_count;
        } catch (const std::bad_alloc &) {break;}
    }
    bank={};
    hse_banks.fetch_and(~bit,std::memory_order_release);
}

inline std::optional<Queued> take_queued(std::uint64_t token,bool hse) {
    std::lock_guard lock(mutex);
    auto *owner=find_queued(token);
    if (!owner || bool((*owner)->hse)!=hse) return {};
    auto item=std::move(*owner);
    release_queued(token);
    return item;
}
inline std::optional<hse_sprite::Sprite> take_hse(std::uint64_t token,std::span<const std::uint8_t> packet) {
    const auto item=take_queued(token,true);
    if (item && std::ranges::equal(packet,item->packet.bytes())) return item->hse;
    return {};
}

// Only the final PATH3 owner calls this. Its stock scanner has already
// accounted for the original bank, and no Hold admission can still refuse.
inline bool hse_tag(const Message &m,const Claim &c) {
    return c.qwc==hse_sprite::qwords &&
        hse_sprite::word<std::uint64_t>(m.packet.data()+c.offset)==hse_sprite::tag &&
        hse_sprite::word<std::uint64_t>(m.packet.data()+c.offset+8)==hse_sprite::regs;
}

template<class Range,class Extent>
inline bool tag_boundaries(std::span<const std::uint8_t> packet,std::span<Range> spans,Extent extent) {
    if (packet.size()&15u) return false;
    unsigned at=0;
    for (const auto &span:spans) {
        const auto bytes=extent(span);
        if ((span.offset&15u) || (bytes&15u) || !bytes || span.offset<at ||
            span.offset>packet.size() || bytes>packet.size()-span.offset) return false;
        while (at<span.offset) {
            const auto tag=hse_sprite::word<std::uint64_t>(packet.data()+at);
            const unsigned loops=tag&0x7fffu, format=(tag>>58)&3u;
            const unsigned nreg=tag>>60 ? tag>>60 : 16;
            const unsigned payload=format==0 ? loops*nreg : format==1 ? (loops*nreg+1)/2 : loops;
            if (payload>=(span.offset-at)/16) return false;
            at+=(1+payload)*16;
        }
        at=span.offset+bytes;
    }
    return true;
}
inline bool tag_boundaries(std::span<const std::uint8_t> packet,std::span<const CompactHse> spans) {
    return tag_boundaries(packet,spans,[](const auto &){return hse_sprite::bytes;});
}

inline bool valid_hse_spans(unsigned qwc,std::span<const CompactHse> spans) {
    unsigned cursor=0;
    for (const auto &sprite:spans) {
        if (qwc<hse_sprite::qwords || (sprite.offset&15u) || sprite.offset<cursor ||
            sprite.offset>qwc*16-hse_sprite::bytes ||
            ((sprite.uv[0]|sprite.uv[1])&0xc000c000u) ||
            (sprite.xy[0]&65535u)>=(sprite.xy[1]&65535u) || (sprite.xy[0]>>16)>=(sprite.xy[1]>>16))
            return false;
        cursor=sprite.offset+hse_sprite::bytes;
    }
    return true;
}

inline std::span<const std::uint8_t> encode_sparse(const Message &m,WireBuffer &buffer,
                                                 std::span<const CompactHse> spans) {
    auto *dst=buffer.data();
    const auto append=[&](const void *src,std::size_t bytes){std::memcpy(dst,src,bytes);dst+=bytes;};
    const auto count=std::uint32_t(spans.size());
    append(&count,sizeof count);
    append(spans.data(),spans.size_bytes());
    unsigned cursor=0;
    for (const auto &sprite:spans) {
        append(m.packet.data()+cursor,sprite.offset-cursor);
        cursor=sprite.offset+hse_sprite::bytes;
    }
    append(m.packet.data()+cursor,m.qwc*16-cursor);
    return {buffer.data(),append_metadata(m,dst)};
}

inline std::span<const std::uint8_t> encode_compact(const Message &m,WireBuffer &buffer) {
    if (m.hse_count) return encode_sparse(m,buffer,std::span(m.hse).first(m.hse_count));
    std::array<CompactHse,2> spans{};
    std::uint32_t count=0;
    {
        std::lock_guard lock(mutex);
        std::array<std::uint64_t,2> owners{};
        for (unsigned i=0;i<m.claim_count && count<spans.size();++i) {
            const auto &c=m.claims[i];
            if (!hse_tag(m,c)) continue;
            const auto owner=find_queued(c.token);
            if (!owner || !(*owner)->hse ||
                !std::ranges::equal((*owner)->packet.bytes(),m.packet.subspan(c.offset,hse_sprite::bytes)))
                continue;
            const auto hud=std::span(m.hud.vertices).first(m.hud.count);
            if (std::ranges::any_of(hud,[&](const auto &v) {
                return v.offset>=c.offset && v.offset<c.offset+hse_sprite::bytes;
            })) continue;
            owners[count]=c.token;
            spans[count++]=compact_hse(c.offset,*(*owner)->hse);
        }
        if (!count || !tag_boundaries(m.packet,std::span(spans).first(count))) return {};
        for (unsigned i=0;i<count;++i) release_queued(owners[i]);
    }
    return encode_sparse(m,buffer,std::span(spans).first(count));
}

inline bool decode_compact(unsigned qwc,std::span<const std::uint8_t> wire,
                           std::span<std::uint8_t,kBankBytes> storage,Message &m) {
    if (!qwc || qwc>kBankBytes/16 || wire.size()<sizeof(std::uint32_t)) return false;
    const auto count=hse_sprite::word<std::uint32_t>(wire.data());
    if (!count || count>m.hse.size() || qwc<count*hse_sprite::qwords) return false;
    const auto span_bytes=count*sizeof(CompactHse);
    const auto raw_bytes=(qwc-count*hse_sprite::qwords)*16u;
    wire=wire.subspan(sizeof count);
    m.hse_count=count;
    m.packet=storage.first(qwc*16);
    if (wire.size()<span_bytes+raw_bytes ||
        !decode_metadata(qwc,wire.subspan(span_bytes+raw_bytes),m) || !valid_message(m)) return false;
    std::memcpy(m.hse.data(),wire.data(),span_bytes);
    const auto spans=std::span(m.hse).first(count);
    if (!valid_hse_spans(qwc,spans)) return false;
    auto raw=wire.subspan(span_bytes,raw_bytes);
    unsigned cursor=0;
    for (unsigned i=0;i<count;++i) {
        const auto &span=m.hse[i];
        const auto end=span.offset+hse_sprite::bytes;
        const auto claims=std::span(m.claims).first(m.claim_count);
        if (std::ranges::any_of(claims,[&](const auto &c) {
            return c.offset<end && span.offset<c.offset+c.qwc*16 &&
                   !(c.offset==span.offset && c.qwc==hse_sprite::qwords);
        })) return false;
        const auto hud=std::span(m.hud.vertices).first(m.hud.count);
        if (std::ranges::any_of(hud,[&](const auto &c) {return c.offset>=span.offset && c.offset<end;}))
            return false;
        const auto n=span.offset-cursor;
        if (n>raw.size()) return false;
        std::memcpy(storage.data()+cursor,raw.data(),n);
        raw=raw.subspan(n);
        cursor=span.offset+hse_sprite::bytes;
    }
    if (raw.size()!=qwc*16-cursor) return false;
    std::memcpy(storage.data()+cursor,raw.data(),raw.size());
    if (!tag_boundaries(m.packet,spans)) return false;
    return true;
}

inline bool take(std::uint64_t token,std::span<const std::uint8_t> packet,native_ui::Canvas &canvas) {
    auto item=take_queued(token,false);
    if (!item || !std::ranges::equal(packet,item->packet.bytes())) return false;
    canvas=std::move(item->canvas);
    return true;
}
inline void drop(std::uint64_t token) {
    std::lock_guard lock(mutex);
    release_queued(token);
}
inline void drop_message(const Message &message) {
    hud_packets::drop(message.hud);
    if (!message.claim_count) return;
    std::lock_guard lock(mutex);
    const auto n=std::min<unsigned>(message.claim_count,kMaxClaims);
    for (unsigned i=0;i<n;++i) release_queued(message.claims[i].token);
}

}

#pragma once
// Diagnostic producer -> DMA ownership only. No caption claims, GS replacement,
// guest pointers, queue submission or interpolation. EE owner only; report after
// EE join. Render must receive a value copy, never consult scratch revisions.
#include "ps2/scratch_revision.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <limits>
#include <type_traits>
#include <mutex>
#include <bit>

namespace ps2::at1_scene_provenance {
constexpr unsigned kBank=8192,kPacket=112,kClaims=64,kReceipts=256;
struct Identity { std::uint64_t transaction{},source_frame{};unsigned actor_slot{},actor_address{},component_address{},component_index{}; };
struct Claim { Identity identity{};unsigned offset{};std::array<std::uint8_t,kPacket> packet{}; };
struct Pending { Claim claim{};scratch_revision::Snapshot first{},last{};bool active{}; };
struct Message {
    std::uint64_t serial{};unsigned bank{},qwc{},count{};
    std::array<Claim,kClaims> claims{};
    std::array<std::uint8_t,kBank> stream{};
};
static_assert(std::is_trivially_copyable_v<Message>);
struct Receipt {std::uint64_t serial{};unsigned bank{},offset{};Identity identity{};};
struct Stats {std::uint64_t staged{},rejected{},attempts{},sealed{},mismatched{},discarded{};bool overflow{};};
inline std::atomic<bool> enabled{false};
inline std::array<std::array<Pending,kClaims>,2> pending;
inline std::array<Receipt,kReceipts> receipts;
inline unsigned receipt_count{};
inline std::uint64_t next_serial=1;
inline bool exhausted{};
inline Stats stats;
struct Primitive {std::uint64_t serial{};unsigned offset{};Identity identity{};std::array<std::uint32_t,20> vertices{};};
inline std::mutex render_mutex;
inline std::array<Primitive,kReceipts> primitives;
inline unsigned primitive_count{};
inline bool primitive_overflow{};
inline std::atomic<std::uint64_t> minimum_serial{1};
inline std::uint64_t last_render_serial{}; // render owner only, never recycled
struct Active {const Claim *claim{};std::uint64_t serial{};unsigned observed{};};
inline thread_local Active active;
struct Scope {
    Active prior;
    Scope(const Claim *claim,std::uint64_t serial):prior(active){active=prior.claim?Active{}:Active{claim,serial,0};}
    ~Scope(){active=prior;}
};
inline bool render_begin(const Message &m) {
    if(!enabled.load(std::memory_order_relaxed)||m.serial<minimum_serial.load()||m.serial<=last_render_serial)return false;
    last_render_serial=m.serial;return true;
}
template<class Vertex> inline void primitive(unsigned prim,const Vertex *v,unsigned count) {
    if(!active.claim||active.observed++||prim!=6||count!=2)return;
    Primitive p;p.serial=active.serial;p.offset=active.claim->offset;p.identity=active.claim->identity;
    for(unsigned i=0;i<2;++i){const auto &a=v[i];auto *w=p.vertices.data()+i*10;
        w[0]=a.x;w[1]=a.y;w[2]=a.z;w[3]=a.u;w[4]=a.v;
        w[5]=unsigned(a.r)|(unsigned(a.g)<<8)|(unsigned(a.b)<<16)|(unsigned(a.a)<<24);
        w[6]=std::bit_cast<std::uint32_t>(a.q);w[7]=std::bit_cast<std::uint32_t>(a.s);w[8]=std::bit_cast<std::uint32_t>(a.t);w[9]=a.f;
    }
    std::lock_guard lock(render_mutex);
    if(primitive_count==kReceipts){primitive_overflow=true;return;}primitives[primitive_count++]=p;
}
inline void discard_pending() noexcept {
    for(auto &bank:pending)for(auto &p:bank){if(p.active)++stats.discarded;p.active=false;}
}
inline void invalidate() noexcept {discard_pending();minimum_serial.store(next_serial);}
inline void configure(bool on) noexcept {
    enabled.store(false,std::memory_order_relaxed);discard_pending();stats={};receipt_count=0;
    minimum_serial.store(next_serial);
    {std::lock_guard lock(render_mutex);primitive_count=0;primitive_overflow=false;}
    // Never reset serial allocation, including disable/re-enable and state load.
    enabled.store(on,std::memory_order_relaxed);
}
inline bool shape(std::span<const std::uint8_t,kPacket> packet) {
    std::uint64_t a,b;std::memcpy(&a,packet.data(),8);std::memcpy(&b,packet.data()+8,8);
    return a==0x60ab400000008001ull&&b==0xffffffffff535316ull;
}
inline bool stage(unsigned offset,std::span<const std::uint8_t,kPacket> packet,Identity identity) {
    if(!enabled.load(std::memory_order_relaxed))return false;
    if(exhausted||offset>=2*kBank||(offset&15)||offset%kBank>kBank-kPacket||!identity.transaction||identity.actor_slot>=30||!shape(packet)){++stats.rejected;return false;}
    // Overlapping 5-qword snapshots cover all 7 qwords, including the last 32
    // bytes which a caption's single snapshot80 would leave unprotected.
    Pending item;item.claim.identity=identity;item.claim.offset=offset;
    std::copy(packet.begin(),packet.end(),item.claim.packet.begin());
    item.first=scratch_revision::snapshot80(offset);item.last=scratch_revision::snapshot80(offset+32);item.active=true;
    if(!scratch_revision::matches(item.first)||!scratch_revision::matches(item.last)){++stats.rejected;return false;}
    auto &bank=pending[offset/kBank];Pending *free=nullptr;
    for(auto &p:bank){
        if(p.active&&(!scratch_revision::matches(p.first)||!scratch_revision::matches(p.last)))p.active=false;
        if(p.active&&p.claim.offset==offset){p=item;++stats.staged;return true;}
        if(!p.active&&!free)free=&p;
    }
    if(!free){++stats.rejected;return false;}*free=item;++stats.staged;return true;
}
inline bool seal(unsigned bank_offset,std::span<const std::uint8_t> bytes,Message &out) {
    if(!enabled.load(std::memory_order_relaxed))return false;
    ++stats.attempts;
    if((bank_offset!=0&&bank_offset!=kBank)||bytes.size()<kPacket||bytes.size()>kBank||(bytes.size()&15)){
        discard_pending();++stats.rejected;return false;
    }
    // Every attempt is terminal. Restoring identical bytes cannot resurrect an
    // old owner, and a failed transfer cannot leak claims into the next DMA.
    auto items=pending[bank_offset/kBank];for(auto &p:pending[bank_offset/kBank])p.active=false;
    std::array<const Pending*,kClaims> ordered{};unsigned count=0;
    for(const auto &p:items)if(p.active){
        const unsigned relative=p.claim.offset-bank_offset;
        if(relative>bytes.size()-kPacket||!scratch_revision::matches(p.first)||!scratch_revision::matches(p.last)||
           !std::equal(p.claim.packet.begin(),p.claim.packet.end(),bytes.begin()+relative)){++stats.mismatched;continue;}
        ordered[count++]=&p;
    }
    if(!count||exhausted)return false;
    std::sort(ordered.begin(),ordered.begin()+count,[](const auto*a,const auto*b){return a->claim.offset<b->claim.offset;});
    Message message{};message.bank=bank_offset;message.qwc=unsigned(bytes.size()/16);unsigned end=0;
    for(unsigned i=0;i<count;++i){auto claim=ordered[i]->claim;claim.offset-=bank_offset;
        if(claim.offset<end){++stats.mismatched;continue;}
        message.claims[message.count++]=claim;end=claim.offset+kPacket;
    }
    if(!message.count)return false;
    message.serial=next_serial;
    if(next_serial==std::numeric_limits<std::uint64_t>::max())exhausted=true;else ++next_serial;
    std::copy(bytes.begin(),bytes.end(),message.stream.begin());out=message;stats.sealed+=message.count;return true;
}
inline bool valid_message(const Message &m) {
    if(!m.serial||(m.bank!=0&&m.bank!=kBank)||m.qwc<7||m.qwc>kBank/16||!m.count||m.count>kClaims)return false;
    unsigned end=0;for(unsigned i=0;i<m.count;++i){const auto &c=m.claims[i];
        if(!c.identity.transaction||c.identity.actor_slot>=30||(c.offset&15)||c.offset<end||c.offset>m.qwc*16-kPacket||
           !shape(c.packet)||!std::equal(c.packet.begin(),c.packet.end(),m.stream.begin()+c.offset))return false;
        end=c.offset+kPacket;
    }return true;
}
inline bool observe_dma(unsigned address,std::span<const std::uint8_t> bytes,bool libraries_loaded,Message *sealed=nullptr) {
    if(!enabled.load(std::memory_order_relaxed))return false;
    if(libraries_loaded||(address!=0x80000000u&&address!=0x80002000u)){discard_pending();++stats.rejected;return false;}
    Message message;
    if(!seal(address&0x3fffu,bytes,message)||!valid_message(message))return false;
    for(unsigned i=0;i<message.count;++i){if(receipt_count==kReceipts){stats.overflow=true;break;}
        const auto &c=message.claims[i];receipts[receipt_count++]={message.serial,message.bank,c.offset,c.identity};}
    if(sealed)*sealed=message;
    return true;
}
inline void write_report(std::FILE *file) {
    std::fprintf(file,",\"dma_provenance\":{\"gif_identity_proven\":false,\"gpu_identity_proven\":false,\"staged\":%llu,\"sealed\":%llu,\"rejected\":%llu,\"mismatched\":%llu,\"overflow\":%s,\"receipts\":[",(unsigned long long)stats.staged,(unsigned long long)stats.sealed,(unsigned long long)stats.rejected,(unsigned long long)stats.mismatched,stats.overflow?"true":"false");
    for(unsigned i=0;i<receipt_count;++i){const auto &r=receipts[i];const auto &id=r.identity;
        std::fprintf(file,"%s{\"serial\":%llu,\"bank\":%u,\"offset\":%u,\"transaction\":%llu,\"source_frame\":%llu,\"actor_slot\":%u,\"actor_address\":%u,\"component_address\":%u,\"component_index\":%u}",i?",":"",(unsigned long long)r.serial,r.bank,r.offset,(unsigned long long)id.transaction,(unsigned long long)id.source_frame,id.actor_slot,id.actor_address,id.component_address,id.component_index);
    }std::fputs("],\"assembled_primitives\":[",file);
    std::lock_guard lock(render_mutex);
    for(unsigned i=0;i<primitive_count;++i){const auto &p=primitives[i];
        std::fprintf(file,"%s{\"serial\":%llu,\"offset\":%u,\"transaction\":%llu,\"source_frame\":%llu,\"actor_slot\":%u,\"component_index\":%u,\"vertices\":[",i?",":"",(unsigned long long)p.serial,p.offset,(unsigned long long)p.identity.transaction,(unsigned long long)p.identity.source_frame,p.identity.actor_slot,p.identity.component_index);
        for(unsigned j=0;j<20;++j)std::fprintf(file,"%s%u",j?",":"",p.vertices[j]);
        std::fputs("]}",file);
    }std::fprintf(file,"],\"primitive_overflow\":%s}",primitive_overflow?"true":"false");
}
}

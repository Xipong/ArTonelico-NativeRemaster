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
// Render-owner sidecar. It tracks the absolute shape-word offset across batch
// commit and final arena relocation, not whichever actor happens to be drawing
// when an older batch flushes. No guest/shader state is changed.
struct GpuPending {Identity identity{};std::uint64_t serial{};unsigned offset{},shape{},batch{},count{},command{},param{};bool bound{},rejected{};};
struct GpuReceipt {GpuPending source{};std::uint64_t submission{};std::array<std::uint32_t,28> shape{};std::array<std::uint32_t,40> setup{};std::array<std::uint32_t,64> params{};unsigned groups_x{},groups_y{};bool queue_completed{};};
inline thread_local std::array<GpuPending,kReceipts> gpu_pending;
inline thread_local unsigned gpu_pending_count{};
inline thread_local std::uint64_t gpu_owner{};
inline std::array<GpuReceipt,kReceipts> gpu_receipts;
inline unsigned gpu_receipt_count{};
inline bool gpu_overflow{};
inline void gpu_shape(std::uint64_t owner,std::size_t word,unsigned kind) {
    if(!active.claim||active.observed!=1||kind!=1||!owner||word>std::numeric_limits<unsigned>::max()||active.serial<minimum_serial.load())return;
    if(gpu_owner!=owner){gpu_pending_count=0;gpu_owner=owner;}
    bool ambiguous=false;
    for(unsigned i=0;i<gpu_pending_count;++i)if(gpu_pending[i].shape==word||
        (gpu_pending[i].serial==active.serial&&gpu_pending[i].offset==active.claim->offset)){
        gpu_pending[i].rejected=true;ambiguous=true; // retain both identities until submission retirement
    }
    if(gpu_pending_count==kReceipts){std::lock_guard lock(render_mutex);gpu_overflow=true;return;}
    gpu_pending[gpu_pending_count++]={active.claim->identity,active.serial,active.claim->offset,unsigned(word),0,0,0,0,false,ambiguous};
}
inline void gpu_batch(std::uint64_t owner,unsigned first,unsigned count,unsigned command,unsigned param) {
    if(gpu_owner!=owner||!count)return;
    for(unsigned i=0;i<gpu_pending_count;++i){auto &p=gpu_pending[i];
        if(p.shape>=first&&(p.shape-first)%28==0&&(p.shape-first)/28<count){if(p.bound){p.rejected=true;continue;}p.batch=first;p.count=count;p.command=command;p.param=param;p.bound=true;}
    }
}
template<class Commands,class Params,class Raster>
inline void gpu_capture(std::uint64_t owner,const Commands &commands,const Params &params,
                        std::span<const std::uint32_t> arena,std::span<const std::uint32_t> shapes,Raster raster) {
    if(gpu_owner!=owner)return;
    const auto count=gpu_pending_count;gpu_pending_count=0; // all outcomes terminal
    for(unsigned i=0;i<count;++i){const auto &p=gpu_pending[i];
        if(!p.bound||p.rejected||p.serial<minimum_serial.load()||p.command>=commands.size()||p.param>=params.size()||
           p.shape>shapes.size()||shapes.size()-p.shape<28||p.batch>shapes.size()||p.count>(shapes.size()-p.batch)/28)continue;
        const auto &c=commands[p.command];const auto &w=params[p.param];
        if(!raster(c)||c.param!=p.param||!c.x||!c.y||w.size()!=64||w[1]!=arena.size()+p.batch||!w[3])continue;
        const auto rec=shapes.subspan(p.shape,28);
        const std::uint64_t setup=std::uint64_t(w[2])+std::uint64_t(rec[0])*40;
        if((rec[1]&3)!=1||setup>arena.size()||arena.size()-setup<40)continue;
        GpuReceipt out;out.source=p;out.submission=owner;out.groups_x=c.x;out.groups_y=c.y;
        std::copy(rec.begin(),rec.end(),out.shape.begin());std::copy_n(arena.begin()+setup,40,out.setup.begin());std::copy(w.begin(),w.end(),out.params.begin());
        std::lock_guard lock(render_mutex);
        if(gpu_receipt_count==kReceipts){gpu_overflow=true;continue;}gpu_receipts[gpu_receipt_count++]=out;
    }
}
template<class Output> inline void gpu_snapshot(std::uint64_t owner,Output &out) {
    out.clear();std::lock_guard lock(render_mutex);
    for(unsigned i=0;i<gpu_receipt_count;++i)if(gpu_receipts[i].submission==owner&&gpu_receipts[i].source.serial>=minimum_serial.load())out.push_back(gpu_receipts[i]);
}
// Called only after the real queue's successful work-done callback, following
// post-worker drain. Exact submission, not a global watermark: unmatched or
// retired source epochs can never inherit a later successful completion.
inline void gpu_completed(std::uint64_t owner) {
    if(!owner)return;
    std::lock_guard lock(render_mutex);
    for(unsigned i=0;i<gpu_receipt_count;++i){auto &r=gpu_receipts[i];
        if(r.submission==owner&&r.source.serial>=minimum_serial.load())r.queue_completed=true;
    }
}
inline void discard_pending() noexcept {
    for(auto &bank:pending)for(auto &p:bank){if(p.active)++stats.discarded;p.active=false;}
}
inline void invalidate() noexcept {discard_pending();minimum_serial.store(next_serial);}
inline void configure(bool on) noexcept {
    enabled.store(false,std::memory_order_relaxed);discard_pending();stats={};receipt_count=0;
    minimum_serial.store(next_serial);
    {std::lock_guard lock(render_mutex);primitive_count=0;primitive_overflow=false;gpu_receipt_count=0;gpu_overflow=false;}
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
    }std::fprintf(file,"],\"primitive_overflow\":%s,\"gpu_command_overflow\":%s,\"gpu_commands\":[",primitive_overflow?"true":"false",gpu_overflow?"true":"false");
    for(unsigned i=0;i<gpu_receipt_count;++i){const auto &g=gpu_receipts[i];const auto &p=g.source;
        std::fprintf(file,"%s{\"serial\":%llu,\"offset\":%u,\"submission\":%llu,\"command\":%u,\"param\":%u,\"shape_word\":%u,\"actor_slot\":%u,\"source_frame\":%llu,\"queue_completion_proven\":%s,\"groups\":[%u,%u],\"shape\":[",i?",":"",(unsigned long long)p.serial,p.offset,(unsigned long long)g.submission,p.command,p.param,p.shape,p.identity.actor_slot,(unsigned long long)p.identity.source_frame,g.queue_completed?"true":"false",g.groups_x,g.groups_y);
        for(unsigned j=0;j<28;++j)std::fprintf(file,"%s%u",j?",":"",g.shape[j]);
        std::fputs("],\"setup\":[",file);for(unsigned j=0;j<40;++j)std::fprintf(file,"%s%u",j?",":"",g.setup[j]);
        std::fputs("],\"params\":[",file);for(unsigned j=0;j<64;++j)std::fprintf(file,"%s%u",j?",":"",g.params[j]);std::fputs("]}",file);
    }std::fputs("]}",file);
}
}

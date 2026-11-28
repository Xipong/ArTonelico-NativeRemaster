#pragma once
// Motion source and opt-in evidence at the real scene draw wrapper. Neither
// observes a whole scene or replays a guest draw. Moving parts carry values,
// not dereferenceable guest pointers, into the ordered render stream.
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/memory.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_camera_projection.hpp"
#include "at1_geometry.hpp"
#include "at1_scene_provenance.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <span>
#include <type_traits>
#include <utility>

namespace ps2::at1_scene_capture {
constexpr unsigned kActors = 30, kActorBytes = 432, kContextBytes = 1184;
// Four scalar loads in source-bound actor draw 0x1b5034, not a guessed camera.
constexpr unsigned kOriginAddress = 0xa0ff98;
struct Actor {
    scene_registry_revision::Snapshot registry_revision{};
    std::uint32_t source_address{}; // provenance only, never dereferenced by a consumer
    std::array<std::uint8_t, kActorBytes> bytes{};
};
constexpr unsigned kSpritePackets=256;
struct SpritePacket {
    std::uint32_t actor_slot{}, actor_address{}, component_address{}, component_index{}, scratch_offset{};
    // Value ownership only. These addresses are provenance, never replay pointers.
    std::array<std::uint8_t,112> packet{};
    std::array<std::uint8_t,32> local_vertices{}, projected_vertices{};
    std::array<std::uint8_t,64> transform{};
    // Source-bound inputs read by actor projection at 0x1b50f0.
    std::array<std::uint8_t,128> view_projection{}; // context+80,+144
    std::array<std::uint8_t,48> model_basis{}; // context+336, excluding position
    std::array<std::uint8_t,16> projected_origin{}; // context+384
};
struct Frame {
    std::uint64_t transaction{}, source_frame{};
    // EE-copied lifecycle witnesses, never read scratch state on render thread.
    std::uint64_t scratch_epoch{}, serial_floor{};
    std::array<Actor, kActors> actors{};
    std::array<std::uint8_t, kContextBytes> context_before{}, context_after{};
    std::array<std::uint8_t,16> origin_before{}, origin_after{};
    std::array<SpritePacket,kSpritePackets> sprites{};
    unsigned sprite_count{}, sprite_rejected{};
    bool sprite_overflow{};
    bool table_unchanged{}, actor_positions_restored{}, origin_unchanged{};
};
struct Stats { std::uint64_t begun{}, completed{}, rejected{}, interrupted{}; };
// One EE producer owns pending state, the report reader receives a value copy.
// Two bounded immutable source endpoints; no per-frame allocation or I/O.
inline std::atomic<bool> enabled{false};
inline std::uint64_t (*frame_number)() = nullptr; // set before EE startup
inline Frame pending, retained, previous;
inline Stats stats;
inline std::uint32_t pending_sp{}, pending_ra{};
inline std::uint64_t pending_epoch{};
inline bool active{}, have_retained{}, have_previous{};
struct SpritePending { unsigned stack{}, actor{}, component{}, index{}, packet{}, context{}; bool active{}; };
inline SpritePending sprite_pending;

inline std::mutex report_mutex;
inline void configure_battle_hse() noexcept;
inline void retire_battle_hse() noexcept;
inline void reset_battle_hse();
inline void reset_actor_motion() noexcept;
inline void configure(bool on, std::uint64_t (*number)() = nullptr) {
    // Host startup/shutdown only: never reconfigure beneath a running EE.
    enabled.store(on);
    at1_scene_provenance::configure(on);
    // The ordinary actor author also needs same-value registry writes. It is
    // independent of the opt-in diagnostic capture and its large snapshots.
    scene_registry_revision::configure(on || number);
    frame_number = number;
    reset_actor_motion();
    active = have_retained = have_previous = false;
    pending = {}; retained = {}; previous = {}; stats = {};sprite_pending={};
    configure_battle_hse();
}
// Same EE owner as scratch/DMAC invalidation. Keep the diagnostic counts,
// but never use endpoints (or a half-built sprite) across guest replacement.
inline void retire_for_guest_reset() {
    at1_scene_provenance::invalidate();
    reset_actor_motion();
    scene_registry_revision::configure(enabled.load(std::memory_order_relaxed) || frame_number);
    if(!enabled.load(std::memory_order_relaxed))return;
    reset_battle_hse();
    std::lock_guard lock(report_mutex);
    if(active)++stats.interrupted;
    active=have_retained=have_previous=false;
    sprite_pending={};
    pending_sp=pending_ra=0;
    pending_epoch=0;
}
inline bool range(unsigned address, unsigned size) {
    return address >= 0x100000 && address <= kRamSize-size && !(address & 15);
}
// 1b5034 calls the 16-byte 127a88 wrapper. The 352-byte projected
// writer saves the wrapper return, not the return of the actor call.
inline bool field_sprite_caller(unsigned sp) noexcept {
    return range(sp,352+16) && load<std::uint64_t>(PS2_RAM+sp+296)==0x127ab0u &&
        load<std::uint64_t>(PS2_RAM+sp+352)==0x1b5294u;
}
inline bool source_matches() {
    // Build uses complete ELF/AOT SHA-256 bindings. This bounded FNV check also
    // refuses ordinary live code drift; it is not a cryptographic attestation.
    constexpr unsigned spans[][3] = {
        {0x1b248c,0x34,0xe44463ca}, {0x1af380,0x6c,0x63fc564b},
        {0x1b5034,0x28c,0x24710ec4}, {0x127a88,0x34,0x129902c6},
        {0x127abc,0x544,0x1235d50b}, {0x128000,0x7d8,0x2ddab0f3},
    };
    for (const auto &span : spans) {
        unsigned hash=2166136261u;
        for (unsigned i=0;i<span[1];++i) hash=(hash^PS2_RAM[span[0]+i])*16777619u;
        if(hash!=span[2])return false;
    }
    return true;
}

// Ordinary field actor route (0x1b5034 -> 0x127a88), not HiP, battle HSE,
// or a later screen-space association. The stamp travels in ignored bits of
// PACKED RGBAQ/UV words. The retail writer overwrites every such word even on
// its unannotated route, so a reused scratch address cannot inherit a stamp.
// Stock register and vertex writes stay at their original positions; only
// the actual color/depth draw may be taken by the native geometry consumer.
namespace actor_motion {
inline constexpr std::uint64_t sprite_tag=0x60ab400000008001ull, sprite_regs=0xffffffffff535316ull;
inline constexpr std::uint64_t strip_tag=0xa0aa400000008001ull, strip_regs=0xffffff5353535316ull;
inline constexpr std::uint32_t magic=0x4d5441u, guard=0x132a9u;
inline constexpr unsigned context=0xd01850, max_parts=32;
inline constexpr std::uint64_t actor_namespace=std::uint64_t{0x41435452}<<32; // ACTR

struct Reservation {
    unsigned sp{}, actor{}, component{}, ordinal{}, slot{}, packet{}, writer{}, vertices{};
    std::uint64_t frame{}, scratch{};
    scene_registry_revision::Snapshot registration{};
};
inline Reservation pending;
struct SourceKey {
    scene_registry_revision::Snapshot registration;
    unsigned actor{}, component{}, resource{}, cel{}, id{}, vertices{}, scale{}, orientation{};
    std::array<std::uint8_t,28> part{};
    bool operator==(const SourceKey &) const=default;
};
struct Life { SourceKey source{}; std::uint64_t frame{}, lifetime{}; };
inline std::array<std::array<Life,max_parts>,kActors> lives{};
inline std::uint64_t next_lifetime{}; // never reused, even if a load reuses the actor and frame
inline std::atomic<std::uint64_t> minimum_lifetime{1};
inline std::uint64_t checked_frame{};
inline bool code_valid{};

inline unsigned ordinal_id(unsigned slot,unsigned part) noexcept { return slot * max_parts + part; }

// Consecutive parts of one actor use the same table. Reuse only an exact
// byte-for-byte witness of the whole table: a new duplicate in any other
// slot revokes uniqueness, even if that write bypassed the registry observer.
struct SlotWitness {
    std::array<std::uint32_t,kActors> table{};
    unsigned actor{}, slot{kActors};
    unsigned unique_slot(unsigned address) noexcept {
        static_assert(kActors==scene_registry_revision::slots);
        constexpr auto bytes=kActors*sizeof(std::uint32_t);
        const auto *source=PS2_RAM+scene_registry_revision::base;
        if (actor==address && std::memcmp(table.data(),source,bytes)==0) return slot;
        std::memcpy(table.data(),source,bytes);
        actor=address;
        slot=kActors;
        for (unsigned i=0;i<kActors;++i) if (table[i]==address) {
            if (slot!=kActors) { slot=kActors; break; }
            slot=i;
        }
        return slot;
    }
};
inline SlotWitness slot_witness;

inline bool stock(std::span<const std::uint8_t> packet,unsigned vertices) noexcept {
    return (vertices==2 || vertices==4) && packet.size()==48u+32u*vertices &&
        load<std::uint64_t>(packet.data())==(vertices==2?sprite_tag:strip_tag) &&
        load<std::uint64_t>(packet.data()+8)==(vertices==2?sprite_regs:strip_regs);
}

inline void reserve(const Cpu &c,unsigned vertices) noexcept {
    pending={};
    const auto family=vertices==2 ? motion_ingress::Family::actor_sprite : motion_ingress::Family::actor_strip;
    motion_ingress::ee.hit(family,motion_ingress::Step::writer);
    // A diagnostic run owns the unannotated packet byte-for-byte.
    if(!frame_number || g_watch_on || enabled.load(std::memory_order_relaxed) || c.r[30].w[0]!=context) return;
    const auto sp=c.r[29].w[0], actor=c.r[20].w[0]-64u, part=c.r[19].w[0], packet=c.r[13].w[0];
    if(!field_sprite_caller(sp) || !range(actor,kActorBytes) || (part&3u) || part<0x100000u || part>kRamSize-28u ||
       packet<kScratchpadBase) return;
    const auto offset=packet-kScratchpadBase, size=48u+32u*vertices;
    if((offset&15u) || offset>=kScratchpadSize || offset%8192u>8192u-size) return;
    const auto writer=load<unsigned>(PS2_RAM+context);
    if(!range(writer,52) || c.r[16].w[0]!=writer || load<unsigned>(PS2_RAM+writer)!=packet) return;
    const auto ordinal=load<unsigned>(PS2_RAM+sp+208);
    if(ordinal>=max_parts || ordinal>=load<unsigned>(PS2_RAM+sp+196)) return;
    // The full field wrapper can be called directly as well as by the
    // 1..29 registry loop. Its actual uniquely registered actor owns this
    // packet, including the primary actor in slot zero, never a guessed slot.
    const auto slot=slot_witness.unique_slot(actor);
    if(slot==kActors) return;
    const auto registration=scene_registry_revision::snapshot(slot);
    const auto frame=frame_number();
    if(!registration.epoch || !frame) return;
    if(frame!=checked_frame) { checked_frame=frame;code_valid=source_matches(); }
    if(!code_valid) return;
    const auto scratch=scratch_revision::snapshot80(offset).epoch;
    if(!scratch) return;
    pending={sp,actor,part,ordinal,slot,packet,writer,vertices,frame,scratch,registration};
    motion_ingress::ee.hit(family,motion_ingress::Step::owned);
}

inline void finish(const Cpu &c) noexcept {
    const auto p=std::exchange(pending,{});
    if(!p.vertices || g_watch_on || frame_number()!=p.frame || c.r[29].w[0]!=p.sp ||
       c.r[20].w[0]!=p.actor+64 || c.r[30].w[0]!=context || c.r[19].w[0]!=p.component ||
       c.r[12].w[0]!=p.packet || !field_sprite_caller(p.sp) || load<unsigned>(PS2_RAM+p.sp+208)!=p.ordinal ||
       load<unsigned>(PS2_RAM+context)!=p.writer ||
       load<unsigned>(PS2_RAM+scene_registry_revision::base+p.slot*4)!=p.actor ||
       scene_registry_revision::snapshot(p.slot)!=p.registration) return;
    const auto offset=p.packet-kScratchpadBase, size=48u+32u*p.vertices;
    if(load<unsigned>(PS2_RAM+p.writer)!=p.packet+size || scratch_revision::snapshot80(offset).epoch!=p.scratch) return;
    const auto packet=std::span<const std::uint8_t>(PS2_SPR+offset,size);
    if(!stock(packet,p.vertices)) return; // excludes the authored-effect cut and every other packet layout
    const auto scale=::at1::camera::active_x_scale();
    if(!std::isfinite(scale) || scale<=0 || scale>1) return;
    const auto bits=std::bit_cast<unsigned>(scale);
    const auto sprite=p.actor+64;
    SourceKey key{p.registration,p.actor,p.component,load<unsigned>(PS2_RAM+sprite+8),
        load<unsigned>(PS2_RAM+sprite+124),load<std::uint16_t>(PS2_RAM+p.actor+8),p.vertices,bits,
        unsigned((load<std::uint64_t>(PS2_RAM+sprite+144)>>33)&3ull)};
    if(key.resource<0x100000u || key.resource>kRamSize-20u || (key.resource&3u)) return;
    std::memcpy(key.part.data(),PS2_RAM+p.component,key.part.size());
    auto &entry=lives[p.slot][p.ordinal];
    if(entry.frame==p.frame) return; // never issue the same identity twice within an endpoint
    if(!entry.lifetime || p.frame<=entry.frame || p.frame-entry.frame!=1 || entry.source!=key) {
        if(next_lifetime==UINT64_MAX) return;
        entry={key,p.frame,++next_lifetime};
    } else entry.frame=p.frame;
    const auto write_ignored=[&](unsigned at,unsigned keep,unsigned data) {
        st32(p.packet+at,(load<unsigned>(packet.data()+at)&((1u<<keep)-1))|(data<<keep));
    };
    write_ignored(36,8,bits&0xffffffu);
    write_ignored(40,8,(bits>>24)|(ordinal_id(p.slot,p.ordinal)<<8));
    write_ignored(44,8,unsigned(entry.lifetime&0xffffffu));
    write_ignored(48,14,unsigned((entry.lifetime>>24)&0x3ffffu));
    write_ignored(52,14,unsigned((entry.lifetime>>42)&0x3ffffu));
    write_ignored(80,14,unsigned(entry.lifetime>>60));
    write_ignored(84,14,guard);
    write_ignored(32,8,magic); // publish last
    motion_ingress::ee.hit(p.vertices==2 ? motion_ingress::Family::actor_sprite : motion_ingress::Family::actor_strip,
                           motion_ingress::Step::stamped);
}

// Render owner. This is called only for a complete original PACKED run at
// a real PATH3 tag. Nothing is associated with a later draw by hashes,
// screen positions or equal material. The scope belongs to the exact kick.
inline bool decode(std::span<const std::uint8_t> packet,at1_geometry::Draw &out) noexcept {
    if(packet.size()!=112 && packet.size()!=176) return false;
    const unsigned vertices=packet.size()==112?2:4;
    const auto w=[&](unsigned byte) { return load<unsigned>(packet.data()+byte); };
    if(!stock(packet,vertices) || (w(32)>>8)!=magic || (w(84)>>14)!=guard || (w(80)>>18)) return false;
    const auto part=w(40)>>16;
    const auto lifetime=std::uint64_t(w(44)>>8)|(std::uint64_t(w(48)>>14)<<24)|
        (std::uint64_t(w(52)>>14)<<42)|(std::uint64_t(w(80)>>14)<<60);
    if(part>=kActors*max_parts || !lifetime ||
       lifetime<minimum_lifetime.load(std::memory_order_acquire)) return false;
    at1_geometry::Draw d{};
    d.header={vertices==2?0x156u:0x154u,load<std::uint64_t>(packet.data()+16),
        std::bit_cast<float>((w(36)>>8)|((w(40)&0xff00u)<<16)),at1_geometry::world|at1_geometry::source_plane,
        vertices,unsigned(at1_geometry::Family::actor),{}};
    d.motion_part=actor_namespace|(std::uint64_t(part)<<2);
    d.motion_lifetime=lifetime;
    const auto color=(w(32)&255)|((w(36)&255)<<8)|((w(40)&255)<<16)|((w(44)&255)<<24);
    for(unsigned i=0;i<vertices;++i) {
        const auto p=48+i*32;
        if(i>= (vertices==2?1u:2u) && (w(p+28)&0x8000u)) return false;
        d.vertices[i]={float(w(p+16)&65535u)/16.f,float(w(p+20)&65535u)/16.f,w(p+24),color,
            float(w(p)&16383u),float(w(p+4)&16383u),1.f}; // XYZ2: fog is latched by the GS kick
    }
    if(!at1_geometry::valid(d)) return false;
    out=d;
    return true;
}

inline at1_geometry::Draw triangle(const at1_geometry::Draw &strip,unsigned ordinal) noexcept {
    auto draw=strip;
    draw.header.prim=(draw.header.prim&~7u)|3u;
    draw.header.count=3;
    draw.motion_part|=ordinal;
    for(unsigned i=0;i<3;++i) draw.vertices[i]=strip.vertices[ordinal+i];
    return draw;
}
} // namespace actor_motion

inline void reset_actor_motion() noexcept {
    actor_motion::pending={}; actor_motion::checked_frame=0; actor_motion::code_valid=false;
    actor_motion::slot_witness={};
    // A queued packet from a discarded source may fall back, but cannot
    // supply motion across reset. Resource keys also include registry epoch.
    const auto last=actor_motion::next_lifetime;
    actor_motion::minimum_lifetime.store(last==UINT64_MAX ? last : last+1,std::memory_order_release);
}
inline void begin(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed))return;
    if(active){++stats.interrupted;active=false;}
    ++stats.begun;
    if(g_watch_on || !range(c.r[29].w[0]-16u,16) || !source_matches()) {++stats.rejected;return;}
    pending={};sprite_pending={};pending.transaction=stats.begun;
    pending.source_frame=frame_number?frame_number():0;
    pending_epoch=scratch_revision::snapshot80(0).epoch;
    pending.scratch_epoch=pending_epoch;
    pending.serial_floor=at1_scene_provenance::minimum_serial.load();
    pending_sp=c.r[29].w[0];pending_ra=c.r[31].w[0];
    for(unsigned i=0;i<kActors;++i){
        auto &actor=pending.actors[i];actor.registry_revision=scene_registry_revision::snapshot(i);actor.source_address=load<std::uint32_t>(PS2_RAM+0xd11e20+i*4);
        if(!actor.source_address)continue;
        if(!range(actor.source_address,kActorBytes)){++stats.rejected;return;}
        // Duplicate entries may be legitimate but cannot prove identity for a
        // replay snapshot. Preserve the game; refuse only this observation.
        for(unsigned j=0;j<i;++j)if(pending.actors[j].source_address==actor.source_address){++stats.rejected;return;}
        std::memcpy(actor.bytes.data(),PS2_RAM+actor.source_address,kActorBytes);
    }
    std::memcpy(pending.context_before.data(),PS2_RAM+0xd01850,kContextBytes);
    std::memcpy(pending.origin_before.data(),PS2_RAM+kOriginAddress,16);
    active=true;
}
// Only the packed two-vertex sprite arm. No consumer attribution is inferred.
inline void sprite_begin(const Cpu &c) {
    actor_motion::reserve(c,2);
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    if(sprite_pending.active)++pending.sprite_rejected;
    sprite_pending={};
    const unsigned sp=c.r[29].w[0], ptr=c.r[13].w[0], actor=c.r[20].w[0]-64u;
    if(g_watch_on||!pending_epoch||scratch_revision::snapshot80(0).epoch!=pending_epoch||!field_sprite_caller(sp)||
       c.r[30].w[0]!=0xd01850||!range(actor,kActorBytes)||
       ptr<0x70000000u||ptr>0x70004000u-112u||(ptr&15)||
       (ptr&8191u)>8192-112||!source_matches()) {++pending.sprite_rejected;return;}
    bool found=false;for(const auto &a:pending.actors)found|=a.source_address==actor;
    if(!found){++pending.sprite_rejected;return;}
    sprite_pending={sp,actor,c.r[19].w[0],load<unsigned>(PS2_RAM+sp+208),ptr,c.r[30].w[0],true};
}
inline void sprite_end(const Cpu &c) {
    actor_motion::finish(c);
    if(!enabled.load(std::memory_order_relaxed)||!active||!sprite_pending.active)return;
    const auto owner=sprite_pending;sprite_pending={};
    if(g_watch_on||scratch_revision::snapshot80(0).epoch!=pending_epoch||c.r[29].w[0]!=owner.stack||c.r[20].w[0]!=owner.actor+64||
       c.r[30].w[0]!=owner.context||c.r[19].w[0]!=owner.component||c.r[12].w[0]!=owner.packet||
       !field_sprite_caller(owner.stack)||
       load<unsigned>(PS2_RAM+owner.stack+208)!=owner.index||
       (frame_number&&frame_number()!=pending.source_frame)||!source_matches()) {++pending.sprite_rejected;return;}
    const auto *packet=PS2_SPR+(owner.packet-0x70000000u);
    if(load<std::uint64_t>(packet)!=0x60ab400000008001ull||
       load<std::uint64_t>(packet+8)!=0xffffffffff535316ull) {++pending.sprite_rejected;return;}
    unsigned slot=0;for(;slot<kActors;++slot)if(pending.actors[slot].source_address==owner.actor)break;
    if(slot==kActors||load<unsigned>(PS2_RAM+0xd11e20+slot*4)!=owner.actor){++pending.sprite_rejected;return;}
    if(pending.sprite_count==kSpritePackets){pending.sprite_overflow=true;return;}
    auto &out=pending.sprites[pending.sprite_count++];
    out.actor_slot=slot;out.actor_address=owner.actor;out.component_address=owner.component;
    out.component_index=owner.index;out.scratch_offset=owner.packet-0x70000000u;
    std::memcpy(out.packet.data(),packet,112);
    std::memcpy(out.local_vertices.data(),PS2_RAM+owner.stack+64,32);
    std::memcpy(out.projected_vertices.data(),PS2_RAM+owner.stack+128,32);
    std::memcpy(out.transform.data(),PS2_RAM+owner.context+208,64);
    std::memcpy(out.view_projection.data(),PS2_RAM+owner.context+80,128);
    std::memcpy(out.model_basis.data(),PS2_RAM+owner.context+336,48);
    std::memcpy(out.projected_origin.data(),PS2_RAM+owner.context+384,16);
    at1_scene_provenance::stage(out.scratch_offset,out.packet,{pending.transaction,pending.source_frame,slot,owner.actor,owner.component,owner.index});
}
// One EE writer, value-copy readers. A rejected/interrupted observation leaves a
// transaction gap, so it cannot accidentally bridge motion over the failure.
inline void retain_completed(const Frame &frame) {
    std::lock_guard lock(report_mutex);
    have_previous=have_retained;
    if(have_retained)previous=retained;
    retained=frame;have_retained=true;++stats.completed;
}
struct Pair { Frame before{}, after{}; };
inline bool consecutive(const Frame &a,const Frame &b) {
    return a.transaction && a.transaction!=~std::uint64_t{} && b.transaction==a.transaction+1 &&
        a.source_frame!=~std::uint64_t{} && b.source_frame==a.source_frame+1 &&
        a.scratch_epoch && a.scratch_epoch==b.scratch_epoch &&
        a.serial_floor && a.serial_floor==b.serial_floor &&
        a.serial_floor==at1_scene_provenance::minimum_serial.load();
}
inline bool latest_pair(Pair &out) {
    std::lock_guard lock(report_mutex);
    if(!have_previous||!have_retained||!consecutive(previous,retained))return false;
    out={previous,retained};return true;
}
inline void end(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    active=false;
    if(sprite_pending.active){++pending.sprite_rejected;sprite_pending={};}
    if(g_watch_on || scratch_revision::snapshot80(0).epoch!=pending_epoch || c.r[29].w[0]!=pending_sp-16u ||
       load<std::uint32_t>(PS2_RAM+c.r[29].w[0]+8)!=pending_ra || !source_matches() ||
       (frame_number && frame_number()!=pending.source_frame)) {++stats.rejected;return;}
    pending.table_unchanged=true;pending.actor_positions_restored=true;
    for(unsigned i=0;i<kActors;++i){
        const auto &actor=pending.actors[i];
        const auto pointer=load<std::uint32_t>(PS2_RAM+0xd11e20+i*4);
        if(pointer!=actor.source_address||scene_registry_revision::snapshot(i)!=actor.registry_revision){pending.table_unchanged=false;continue;}
        if(pointer && std::memcmp(actor.bytes.data()+96,PS2_RAM+pointer+96,16))pending.actor_positions_restored=false;
    }
    std::memcpy(pending.context_after.data(),PS2_RAM+0xd01850,kContextBytes);
    std::memcpy(pending.origin_after.data(),PS2_RAM+kOriginAddress,16);
    pending.origin_unchanged=pending.origin_before==pending.origin_after;
    retain_completed(pending);
}
inline bool latest(Frame &out) {
    std::lock_guard lock(report_mutex);
    if(!have_retained)return false;
    out=retained;return true;
}
// Separate retail battle producer. This is an EE-thread-only observer, not a
// claim for the 112-byte world sprite join.
struct BattleHsePacket {
    std::uint64_t source_frame{};
    unsigned battle{}, actor{}, actor_id{}, side{}, resource{}, cel{},
        ordinal{}, part_count{}, part{}, writer_pc{}, scratch_offset{};
    std::array<std::uint8_t,176> packet{};
    std::array<std::uint8_t,64> projected{};
    // Optional handoff to the EE-side DMA observer. Never consult live
    // scratch revisions on the render thread; matching still is not DMA proof.
    std::array<scratch_revision::Snapshot,3> completed_writes{};
    bool scratch_unchanged() const noexcept {
        for(const auto &s:completed_writes)if(!scratch_revision::matches(s))return false;
        return true;
    }
};

class BattleHsePacketObserver {
    static constexpr unsigned kWriter=0xade9c0, kBattleRoot=0x863dd0,
        kFirstActor=0xdfee0, kActorStride=35904, kSprite=28080;
    unsigned battle_{}, actor_{}, id_{}, side_{}, context_{}, stack_{};
    std::uint64_t frame_{};
    bool renderer_{};
    struct Pending {
        unsigned pc{}, packet{}, part{}, ordinal{}, count{}, resource{}, cel{}, z_override{};
        std::array<scratch_revision::Snapshot,3> writes{}; // qwords 0..4,5..9,6..10
    } pending_;

    static bool ram(unsigned at, unsigned n, unsigned align=4) noexcept {
        return at>=0x100000 && at<=kRamSize-n && !(at&(align-1));
    }
    static unsigned word(unsigned at) noexcept {return load<std::uint32_t>(PS2_RAM+at);}
    static bool code_matches() noexcept {
        // FNV detects live drift; the AOT owner authenticates the complete ELF/units.
        constexpr unsigned spans[][3]={
            {0x12fe80,0x1c,0x8b9dda4e}, {0x1d573c,0x2ac,0xf99d22c6},
            {0x1db800,0x158,0x6b1563a8}, {0x127a88,0x578,0x2ea0c9c4},
            {0x128000,0x7d8,0x2ddab0f3}, {0x128f2c,0x110,0x45e4394c},
        };
        for(const auto &s:spans){
            unsigned h=2166136261u;
            for(unsigned i=0;i<s[1];++i) h=(h^PS2_RAM[s[0]+i])*16777619u;
            if(h!=s[2])return false;
        }
        return true;
    }
    bool owns(std::uint64_t frame) const noexcept {
        return actor_ && !g_watch_on && frame==frame_ && word(kBattleRoot)==battle_ &&
            word(actor_+36)==id_ && word(actor_+32)==side_ &&
            PS2_RAM[actor_+8] && PS2_RAM[actor_+35817] && word(context_)==kWriter;
    }
    bool sprite_stack(const Cpu &c) const noexcept {
        const auto sp=c.r[29].w[0];
        return sp==stack_-496 && c.r[20].w[0]==actor_+kSprite && c.r[16].w[0]==kWriter &&
            load<std::uint64_t>(PS2_RAM+sp+296)==0x127ab0 &&
            load<std::uint64_t>(PS2_RAM+sp+352)==0x1db93c &&
            load<std::uint64_t>(PS2_RAM+sp+384)==0x1d582c &&
            load<std::uint64_t>(PS2_RAM+sp+472)==0x12fe90;
    }
    static bool written_exactly(const Pending &p,
        std::array<scratch_revision::Snapshot,3> &completed) noexcept {
        // Both arms execute the same per-qword writes through the shared tail.
        // Unwritten packed lanes are not inferred to be zero.
        const unsigned xyz=1u+unsigned(p.z_override!=0);
        const unsigned deltas[]={2,1,4,2,xyz,2,xyz,2,xyz,2,xyz};
        constexpr unsigned first[]={0,5,6};
        for(unsigned i=0;i<p.writes.size();++i){
            const auto &before=p.writes[i];
            const auto after=scratch_revision::snapshot80(before.offset);
            completed[i]=after;
            if(!before.epoch || after.epoch!=before.epoch)return false;
            for(unsigned q=0;q<5;++q){
                const auto a=before.revisions[q], b=after.revisions[q];
                if(b<a || b-a!=deltas[first[i]+q])return false;
            }
        }
        return true;
    }
public:
    // AOT EE owner only. The thunk return retires the in-flight writer, not
    // packets already completed and waiting for their normal DMA flush.
    void clear() noexcept {*this={};}

    // PRE 1d573c; new actor entry invalidates the previous invocation.
    bool actor_enter(const Cpu &c,std::uint64_t frame) noexcept {
        clear();
        const auto actor=c.r[5].w[0], sp=c.r[29].w[0], ctx=c.r[4].w[0];
        if(g_watch_on || c.r[31].d[0]!=0x12fe90 || sp<496 || !ram(sp-496,496,16) ||
           !ram(ctx,1184,16) || word(ctx)!=kWriter)return false;
        const auto b=word(kBattleRoot);
        if(!ram(b,kFirstActor+23*kActorStride,16) || actor<b+kFirstActor)return false;
        const auto off=actor-(b+kFirstActor);
        if(off%kActorStride || off/kActorStride>=23 || !code_matches())return false;
        battle_=b; actor_=actor; id_=word(actor+36); side_=word(actor+32);
        context_=ctx; stack_=sp; frame_=frame;
        if(owns(frame))return true;
        clear();return false;
    }

    // PRE 1db800, only the renderer called by this actor invocation.
    bool renderer_enter(const Cpu &c,std::uint64_t frame) noexcept {
        if(renderer_ || !owns(frame) || c.r[31].d[0]!=0x1d582c || c.r[29].w[0]!=stack_-96 ||
           c.r[4].w[0]!=context_ || c.r[5].w[0]!=actor_+kSprite-16){clear();return false;}
        renderer_=true;return true;
    }

    // PRE 12820c / 1285c0: both calculate the new cursor from r13, not r12.
    bool reserve(const Cpu &c,std::uint64_t frame,unsigned pc) noexcept {
        if(pending_.pc || !renderer_ || !owns(frame) || !sprite_stack(c) ||
           (pc!=0x12820c && pc!=0x1285c0)){clear();return false;}
        const auto sp=c.r[29].w[0], packet=c.r[13].w[0], part=c.r[19].w[0];
        const auto ordinal=word(sp+208), count=word(sp+196);
        if(packet<kScratchpadBase || !ram(part,28) || ordinal>=count || count>255 ||
           word(kWriter)!=packet)return false;
        const auto offset=packet-kScratchpadBase;
        if((offset&15) || offset>=kScratchpadSize || offset%8192>8192-176)return false;
        const auto resource=word(actor_+kSprite+8);
        if(!ram(resource,20))return false;
        pending_={pc,packet,part,ordinal,count,resource,load<std::uint16_t>(PS2_RAM+actor_+kSprite+126),word(sp+192),
            {scratch_revision::snapshot80(offset),scratch_revision::snapshot80(offset+80),
             scratch_revision::snapshot80(offset+96)}};
        return true;
    }

    // PRE 128728: culls also reach this label; only an exact reservation can
    // complete. One value per successful tail, no allocation or replay handle.
    bool finish(const Cpu &c,std::uint64_t frame,BattleHsePacket &out) noexcept {
        const auto p=pending_;pending_={};
        if(!p.pc)return false;
        if(!owns(frame) || !sprite_stack(c)){clear();return false;}
        const auto sp=c.r[29].w[0];
        if(c.r[12].w[0]!=p.packet || c.r[19].w[0]!=p.part || word(sp+208)!=p.ordinal || word(sp+196)!=p.count ||
           word(sp+192)!=p.z_override || word(actor_+kSprite+8)!=p.resource ||
           load<std::uint16_t>(PS2_RAM+actor_+kSprite+126)!=p.cel || word(kWriter)!=p.packet+176)return false;
        const auto offset=p.packet-kScratchpadBase;
        const auto *bytes=PS2_SPR+offset;
        const auto alpha=load<std::uint32_t>(bytes+44);
        if(load<std::uint64_t>(bytes)!=0xa0aa400000008001ull ||
           load<std::uint64_t>(bytes+8)!=0xffffff5353535316ull || !alpha || alpha>255)return false;
        BattleHsePacket value{frame_,battle_,actor_,id_,side_,p.resource,p.cel,p.ordinal,p.count,p.part,p.pc,offset};
        if(!written_exactly(p,value.completed_writes))return false;
        std::memcpy(value.projected.data(),PS2_RAM+sp+128,value.projected.size());
        for(unsigned i=0;i<4;++i){
            const auto *projected=value.projected.data()+16*i;
            const auto *xyz=bytes+64+32*i;
            if(std::memcmp(xyz,projected,8) || std::memcmp(xyz+12,projected+12,4) ||
               load<std::uint32_t>(xyz+8)!=(p.z_override?p.z_override:load<std::uint32_t>(projected+8)))return false;
        }
        std::memcpy(value.packet.data(),bytes,value.packet.size());
        out=value;return true;
    }
};

// Independent bounded EE journal. A CPU packet gets DMA provenance only at
// the ordered channel-2 handoff. A matching GIF kick can own a separate
// triangle raster observation; it never becomes a sprite replay claim.
// A range rides only the byte stream that was sealed by the original DMA.
// `at` is rebased by PATH3; the source identity never changes. No guest or
// journal pointer crosses a queue. Both the wire and report have fixed bounds.
namespace hse_gif {
constexpr unsigned kQwords=11, kBytes=kQwords*16, kBank=8192;
constexpr unsigned kMaxClaims=64, kRecent=256;
static_assert(kBank/kBytes<=kMaxClaims);
constexpr std::uint64_t kTag=0xa0aa400000008001ull, kRegs=0xffffff5353535316ull;
struct Claim {
    std::uint64_t epoch, packet_id, dma_sequence;
    std::uint32_t address, qwc, offset, at;
    bool operator==(const Claim &) const=default;
};
static_assert(std::is_trivially_copyable_v<Claim> && sizeof(Claim)==40);
inline std::atomic<std::uint64_t> epoch{1};
inline bool current(const Claim &c) {return c.epoch==epoch.load(std::memory_order_acquire);}
inline bool contains(const Claim &c, std::size_t begin, std::size_t size) {
    return c.at>=begin && c.at-begin<=size && kBytes<=size-(c.at-begin);
}
inline bool valid(const Claim &c) {
    return c.packet_id && c.dma_sequence && (c.address==0x80000000u || c.address==0x80002000u) &&
        c.qwc>=kQwords && c.qwc<=kBank/16 && ((c.offset|c.at)&15)==0 && c.offset<=c.qwc*16-kBytes;
}
struct Kick {
    unsigned xyz2_ordinal; // 1-based among the four real XYZ2 descriptors, not receipt append order
    std::uint64_t tex0;
    // x/y/z, u/v, packed rgba and raw float bits q/s/t, fog; no resource handles.
    std::array<std::array<std::uint32_t,10>,3> vertices;
};
struct Result {
    std::array<Kick,2> kicks{};
    unsigned count{};
    bool complete{};
};
constexpr unsigned kShapeWords=28, kSetupWords=40, kParamWords=64;
enum class RasterStage : std::uint8_t {
    none, refused, culled, hw_only, appended, prepared, submitted, completed, failed, unobserved, stale
};
struct Raster {
    RasterStage stage{};
    // Only populated after checking the final relocated compute command.
    std::uint64_t submission{};
    unsigned command{}, param{}, word{}, batch_first{}, batch_count{}, x{}, y{};
    std::array<std::uint32_t,kShapeWords> shape{};
    std::array<std::uint32_t,kSetupWords> setup{};
    std::array<std::uint32_t,kParamWords> params{};
};
struct Slot { Claim sealed{}; Result result{}; std::array<Raster,2> raster{}; };
inline std::mutex mutex;
inline std::array<Slot,kRecent> slots;
inline Slot &slot(std::uint64_t id) {return slots[(id-1)%kRecent];}
inline void reset(bool clear) {
    std::lock_guard lock(mutex);
    epoch.fetch_add(1,std::memory_order_release);
    if(clear) slots={};
    else for(auto &s:slots)for(auto &r:s.raster)
        if(r.stage==RasterStage::appended || r.stage==RasterStage::prepared || r.stage==RasterStage::submitted)
            r.stage=RasterStage::stale;
}
inline void seal(const Claim &claim) {
    std::lock_guard lock(mutex);
    slot(claim.packet_id)={claim,{}};
}
struct RasterKey { Claim sealed; unsigned endpoint; };
inline Raster *raster_slot(const RasterKey &key) { // under mutex
    if(key.endpoint<3 || key.endpoint>4 || !key.sealed.packet_id || !current(key.sealed))return nullptr;
    auto &s=slot(key.sealed.packet_id);
    return s.sealed==key.sealed ? &s.raster[key.endpoint-3] : nullptr;
}
// Install only around the actual GS-to-GPU call. Nested or unrelated draws
// cannot take this key.
struct RasterScope;
inline thread_local RasterScope *raster_scope;
struct RasterScope {
    RasterKey key;
    const void *state, *vertices;
    RasterScope *const previous;
    bool taken{};
    RasterScope(Claim claim,unsigned endpoint,const void *s,const void *v)
        :key{claim,endpoint},state(s),vertices(v),previous(raster_scope) {
        key.sealed.at=key.sealed.offset;
        raster_scope=previous?nullptr:this;
    }
    ~RasterScope(){raster_scope=previous;}
    RasterScope(const RasterScope &)=delete;
};
inline const RasterKey *take_raster(const void *state,const void *vertices,int count) {
    auto *s=raster_scope;
    if(!s || s->taken || count!=3 || s->state!=state || s->vertices!=vertices)return nullptr;
    s->taken=true;
    std::lock_guard lock(mutex);
    if(auto *r=raster_slot(s->key);r && r->stage==RasterStage::none){r->stage=RasterStage::refused;return &s->key;}
    return nullptr;
}
inline void raster_decline(const RasterKey *key,RasterStage stage) {
    if(!key)return;
    std::lock_guard lock(mutex);
    if(auto *r=raster_slot(*key);r && r->stage==RasterStage::refused)r->stage=stage;
}

// Render-owner worklist. An open batch can survive unrelated submissions.
struct RasterPending {
    RasterKey key;
    std::uint64_t owner;
    std::size_t word, first;
    unsigned count, command, param, setup_count;
    bool bound, rejected;
};
inline thread_local std::array<RasterPending,kRecent*2> raster_pending;
inline thread_local unsigned raster_count;
inline void raster_append(const RasterKey &key,std::uint64_t owner,std::size_t word,unsigned kind) {
    if(!owner || kind!=0)return;
    std::lock_guard lock(mutex);
    auto *r=raster_slot(key);
    if(!r || r->stage!=RasterStage::refused)return;
    unsigned keep=0;
    bool duplicate=false;
    for(unsigned i=0;i<raster_count;++i){
        auto p=raster_pending[i];
        if(!raster_slot(p.key))continue;
        if(p.owner==owner && p.word==word)p.rejected=duplicate=true;
        raster_pending[keep++]=p;
    }
    raster_count=keep;
    if(raster_count==raster_pending.size())return;
    raster_pending[raster_count++]={key,owner,word,0,0,0,0,0,false,duplicate};
    r->stage=RasterStage::appended;
}
inline void raster_batch(std::uint64_t owner,std::size_t first,unsigned count,unsigned command,unsigned param,
                         unsigned setups,bool rewritten) {
    for(unsigned i=0;i<raster_count;++i){
        auto &p=raster_pending[i];
        if(p.owner!=owner || p.word<first || (p.word-first)%kShapeWords || (p.word-first)/kShapeWords>=count)continue;
        if(p.bound || rewritten)p.rejected=true;
        p.first=first;p.count=count;p.command=command;p.param=param;p.setup_count=setups;p.bound=true;
    }
}
inline void raster_discard_open(std::uint64_t owner,std::size_t first) {
    if(!raster_count)return;
    std::lock_guard lock(mutex);
    unsigned keep=0;
    for(unsigned i=0;i<raster_count;++i){
        const auto &p=raster_pending[i];
        if(p.owner==owner && !p.bound && p.word>=first){
            if(auto *r=raster_slot(p.key))r->stage=RasterStage::refused;
        } else raster_pending[keep++]=p;
    }
    raster_count=keep;
}
template<class Commands,class Params,class IsRaster>
inline bool raster_prepare(std::uint64_t owner,const Commands &commands,const Params &params,
                           std::span<const std::uint32_t> arena,std::span<const std::uint32_t> shapes,
                           std::size_t open_words,IsRaster is_raster,bool skip) {
    if(!raster_count)return false;
    std::lock_guard lock(mutex);
    bool prepared=false;
    unsigned keep=0;
    for(unsigned i=0;i<raster_count;++i){
        auto p=raster_pending[i];
        auto *r=raster_slot(p.key);
        if(!r || r->stage!=RasterStage::appended)continue;
        if(p.owner==owner && !p.bound && !p.rejected && p.word>=shapes.size() && p.word-shapes.size()<open_words){
            // Exactly the same move as Shapes::restart (also for post writes).
            p.word-=shapes.size();++p.owner;raster_pending[keep++]=p;continue;
        }
        r->stage=RasterStage::refused;
        if(skip || p.owner!=owner || !p.bound || p.rejected || p.command>=commands.size() || p.param>=params.size() ||
           p.first>shapes.size() || p.count>(shapes.size()-p.first)/kShapeWords || p.word<p.first ||
           (p.word-p.first)%kShapeWords || (p.word-p.first)/kShapeWords>=p.count)continue;
        const auto &cmd=commands[p.command];const auto &w=params[p.param];
        if(!is_raster(cmd) || cmd.param!=p.param || w.size()!=kParamWords || !w[3] ||
           cmd.x!=std::min(w[3],1024u) || cmd.y!=(std::uint64_t(w[3])+1023)/1024 ||
           std::uint64_t(w[1])!=arena.size()+p.first || w[2]>arena.size() ||
           p.setup_count>(arena.size()-w[2])/kSetupWords || w[10]!=~0u ||
           arena.size()+p.word>std::numeric_limits<unsigned>::max())continue;
        const auto shape=shapes.subspan(p.word,kShapeWords);
        if((shape[1]&0xffu)!=0 || shape[0]>=p.setup_count)continue;
        const auto setup=arena.subspan(w[2]+std::size_t(shape[0])*kSetupWords,kSetupWords);
        r->submission=owner;r->word=unsigned(arena.size()+p.word);r->batch_first=w[1];r->batch_count=p.count;
        r->command=p.command;r->param=p.param;r->x=cmd.x;r->y=cmd.y;
        std::copy(shape.begin(),shape.end(),r->shape.begin());
        std::copy(setup.begin(),setup.end(),r->setup.begin());
        std::copy(w.begin(),w.end(),r->params.begin());
        r->stage=RasterStage::prepared;prepared=true;
    }
    raster_count=keep;
    return prepared;
}
inline bool raster_submit_status(std::uint64_t owner,RasterStage from,RasterStage to) {
    std::lock_guard lock(mutex);
    bool matched=false;
    for(auto &s:slots)if(current(s.sealed))for(auto &r:s.raster)
        if(r.submission==owner && r.stage==from){r.stage=to;matched=true;}
    return matched;
}
inline void report_raster(std::FILE *file,const Raster &r) {
    if(r.stage==RasterStage::none){std::fputs("null",file);return;}
    constexpr const char *names[]={"none","refused","culled","hw_only","appended","prepared","submitted",
                                   "completed","failed","completion_unobserved","stale"};
    std::fprintf(file,"{\"status\":\"%s\",\"queue_completion_proven\":%s,\"present_proven\":false,\"command\":",
                 names[unsigned(r.stage)],r.stage==RasterStage::completed?"true":"false");
    if(!r.submission){std::fputs("null}",file);return;}
    std::fprintf(file,"{\"submission\":%llu,\"index\":%u,\"param\":%u,\"shape_word\":%u,\"batch_first_word\":%u,"
                      "\"batch_count\":%u,\"groups_x\":%u,\"groups_y\":%u,\"kind\":0,\"depth\":\"%s\"",
                 (unsigned long long)r.submission,r.command,r.param,r.word,r.batch_first,r.batch_count,r.x,r.y,
                 !(r.setup[0]&512u)?"disabled":((r.setup[7]>>8)&3u)==0?"never":((r.setup[7]>>8)&3u)==1?"always":"tested");
    const auto words=[&](const char *name,const auto &a){
        std::fprintf(file,",\"%s\":[",name);
        for(unsigned i=0;i<a.size();++i)std::fprintf(file,"%s%u",i?",":"",a[i]);
        std::fputs("]",file);
    };
    words("shape_words",r.shape);words("setup_words",r.setup);words("param_words",r.params);
    std::fputs("}}",file);
}
inline void report(std::FILE *file,const Claim &source) {
    std::lock_guard lock(mutex);
    const auto &s=slot(source.packet_id);
    if(s.sealed!=source || !s.result.complete){std::fputs("null",file);return;}
    std::fprintf(file,"{\"epoch\":%llu,\"packet_id\":%llu,\"prim\":4,\"kicks\":[",
                 (unsigned long long)source.epoch,(unsigned long long)source.packet_id);
    for(unsigned i=0;i<s.result.count;++i){
        const auto &k=s.result.kicks[i];
        std::fprintf(file,"%s{\"xyz2_ordinal\":%u,\"tex0\":%llu,\"vertices\":[",i?",":"",k.xyz2_ordinal,(unsigned long long)k.tex0);
        for(unsigned j=0;j<k.vertices.size();++j){
            std::fputs(j?",[":"[",file);
            for(unsigned w=0;w<k.vertices[j].size();++w)std::fprintf(file,"%s%u",w?",":"",k.vertices[j][w]);
            std::fputs("]",file);
        }
        std::fputs("],\"raster\":",file);
        report_raster(file,s.raster[k.xyz2_ordinal-3]);
        std::fputs("}",file);
    }
    std::fputs("]}",file);
}

// Transient on the real GS owner, installed only for a full owned PACKED run.
// Publish the run and all actual kicks together, or nothing. In particular a
// zero-kick ADC run is distinct from a claim consumed in the wrong GIF phase.
struct Assembly;
inline thread_local Assembly *active;
struct Assembly {
    const Claim claim;
    Result result;
    Assembly *const previous;
    unsigned endpoint{}, expected{}, seen{};
    bool refused{};
    explicit Assembly(Claim c):claim(c),previous(active) {active=previous?nullptr:this;}
    ~Assembly(){active=previous;}
    void xyz2(unsigned ordinal, bool adc) {
        endpoint=ordinal;
        if(ordinal>=3 && !adc)expected|=1u<<ordinal;
    }
    template<class Vertex> unsigned kick(unsigned prim,const Vertex *vertices,unsigned n,std::uint64_t tex0) {
        if(prim!=4 || n!=3 || endpoint<3 || endpoint>4) {refused=true;return 0;}
        const unsigned bit=1u<<endpoint;
        if(!(expected&bit) || (seen&bit) || result.count==result.kicks.size()) {refused=true;return 0;}
        seen|=bit;
        auto &k=result.kicks[result.count++];k.xyz2_ordinal=endpoint;k.tex0=tex0;
        for(unsigned i=0;i<n;++i){
            const auto &v=vertices[i];
            k.vertices[i]={v.x,v.y,v.z,v.u,v.v,
                unsigned(v.r)|(unsigned(v.g)<<8)|(unsigned(v.b)<<16)|(unsigned(v.a)<<24),
                std::bit_cast<std::uint32_t>(v.q),std::bit_cast<std::uint32_t>(v.s),std::bit_cast<std::uint32_t>(v.t),v.f};
        }
        return endpoint;
    }
    void finish() {
        if(previous || refused || seen!=expected || !current(claim))return;
        std::lock_guard lock(mutex);
        if(!current(claim))return;
        auto &s=slot(claim.packet_id);
        Claim sealed=claim;sealed.at=sealed.offset;
        if(s.sealed!=sealed || s.result.complete)return;
        result.complete=true;s.result=result;
    }
};
}

class BattleHseCapture {
    enum class State : std::uint8_t { cpu_only, waiting, dma };
    struct Receipt {
        BattleHsePacket source{};
        std::uint64_t dma_sequence{};
        unsigned dma_address{}, dma_qwc{};
        State state{};
        hse_gif::Claim seal{};
        std::uint64_t packet_id{};
    };
    static constexpr unsigned kBank=hse_gif::kBank, kRecent=hse_gif::kRecent, kPacket=hse_gif::kBytes;
    std::array<Receipt,kRecent> recent_{};
    unsigned next_{}, size_{}, waiting_{};
    std::uint64_t observed_{}, joined_{}, dma_sequence_{};

    void discard(Receipt &r) noexcept {
        if(r.state==State::waiting){r.state=State::cpu_only;--waiting_;}
    }
public:
    BattleHsePacketObserver writer;
    void configure() noexcept {
        retire();next_=size_=0;observed_=joined_=dma_sequence_=0;
        hse_gif::reset(true);
    }
    void retire() noexcept {
        writer.clear();
        if(waiting_)for(auto &r:recent_)discard(r);
    }
    void remember(const BattleHsePacket &packet) noexcept {
        // Only a successful writer tail calls this. Stale or ambiguous ranges
        // cannot lend their identity to a newer packet at the same address.
        auto &r=recent_[next_];
        bool unambiguous=true;
        if(waiting_)for(auto &older:recent_)if(older.state==State::waiting){
            const auto a=older.source.scratch_offset, b=packet.scratch_offset;
            if(a<b+kPacket&&b<a+kPacket){unambiguous&=!older.source.scratch_unchanged();discard(older);}
        }
        discard(r);
        r={packet};
        r.packet_id=++observed_;
        if(unambiguous&&packet.scratch_unchanged()){r.state=State::waiting;++waiting_;}
        next_=(next_+1)%kRecent;
        if(size_<kRecent)++size_;
    }

    template<class Deliver>
    [[gnu::noinline]] void transfer(unsigned address, std::span<const std::uint8_t> bytes,
                                 bool normal, bool libraries, std::uint64_t frame, Deliver &&deliver) {
        const auto sequence=++dma_sequence_; // EE channel-2 order, not a render-queue serial
        if(libraries||g_watch_on){retire();deliver(bytes.data(),{});return;}
        if(!waiting_||!(address&0x80000000u)){deliver(bytes.data(),{});return;}
        const auto bank=(address&(kScratchpadSize-1))/kBank*kBank;
        const bool supported=normal&&address==(0x80000000u|bank)&&
            bytes.size()>=kPacket&&bytes.size()<=kBank&&!(bytes.size()&15);
        const bool crosses=bytes.size()>kBank-(address&(kBank-1));
        std::array<Receipt*,kRecent> matches;
        unsigned count=0;
        for(auto &r:recent_)if(r.state==State::waiting){
            const auto &p=r.source;
            const bool in_bank=p.scratch_offset/kBank==bank/kBank;
            if(p.source_frame!=frame){discard(r);continue;}
            if(!in_bank&&!crosses)continue;
            discard(r); // every transfer touching the bank is terminal
            if(supported&&in_bank&&p.scratch_offset-bank<=bytes.size()-kPacket&&p.scratch_unchanged())
                matches[count++]=&r;
        }
        if(!count){deliver(bytes.data(),{});return;}
        // The copy accepted below is the one passed to the original GIF
        // delivery owner, not a second read of SPR or a second submission.
        alignas(16) std::array<std::uint8_t,kBank> owned;
        std::memcpy(owned.data(),bytes.data(),bytes.size());
        // Pending ranges cannot overlap; a scratch bank fits at most 46.
        std::array<hse_gif::Claim,kBank/kPacket> claims;
        unsigned admitted=0;
        const auto epoch=hse_gif::epoch.load(std::memory_order_acquire);
        for(unsigned i=0;i<count;++i){
            auto &r=*matches[i];const auto &p=r.source;
            const auto offset=p.scratch_offset-bank;
            if(!std::memcmp(owned.data()+offset,p.packet.data(),kPacket)){
                r.state=State::dma;r.dma_sequence=sequence;r.dma_address=address;
                r.dma_qwc=unsigned(bytes.size()/16);++joined_;
                if(admitted<claims.size()){
                    r.seal={epoch,r.packet_id,sequence,address,r.dma_qwc,offset,offset};
                    hse_gif::seal(r.seal);
                    claims[admitted++]=r.seal;
                }
            }
        }
        std::sort(claims.begin(),claims.begin()+admitted,[](const auto &a,const auto &b){return a.at<b.at;});
        deliver(owned.data(),std::span(claims).first(admitted));
    }
    void report(std::FILE *file) const {
        std::fprintf(file,",\"battle_hse\":{\"scope\":\"ee-channel2-path3-handoff\",\"gif_identity_proven\":false,\"gpu_identity_proven\":false,\"observed\":%llu,\"dma_joined\":%llu,\"evicted\":%llu,\"packets\":[",
                     (unsigned long long)observed_,(unsigned long long)joined_,(unsigned long long)(observed_-size_));
        auto hex=[&](const auto &bytes){for(auto byte:bytes)std::fprintf(file,"%02x",unsigned(byte));};
        for(unsigned i=0;i<size_;++i){
            const auto &r=recent_[(next_+kRecent-size_+i)%kRecent];const auto &p=r.source;
            std::fprintf(file,"%s{\"source_frame\":%llu,\"scratch_epoch\":%llu,\"battle\":%u,\"actor\":%u,\"actor_id\":%u,\"side\":%u,\"resource\":%u,\"cel\":%u,\"ordinal\":%u,\"part_count\":%u,\"part\":%u,\"writer_pc\":%u,\"scratch_offset\":%u,\"dma\":",
                 i?",":"",(unsigned long long)p.source_frame,(unsigned long long)p.completed_writes[0].epoch,
                 p.battle,p.actor,p.actor_id,p.side,p.resource,p.cel,p.ordinal,p.part_count,p.part,p.writer_pc,p.scratch_offset);
            if(r.state==State::dma)
                std::fprintf(file,"{\"sequence\":%llu,\"address\":%u,\"qwc\":%u,\"offset\":%u}",
                         (unsigned long long)r.dma_sequence,r.dma_address,r.dma_qwc,p.scratch_offset-(r.dma_address&0x3fffu));
            else std::fputs("null",file);
            std::fputs(",\"gif_cpu\":",file);
            if(r.seal.packet_id)hse_gif::report(file,r.seal);else std::fputs("null",file);
            std::fputs(",\"packet\":\"",file);hex(p.packet);
            std::fputs("\",\"projected\":\"",file);hex(p.projected);std::fputs("\"}",file);
        }
        std::fputs("]}",file);
    }
};
inline BattleHseCapture battle_hse;
inline void configure_battle_hse() noexcept {battle_hse.configure();}
inline void retire_battle_hse() noexcept {battle_hse.retire();}
inline void reset_battle_hse() {
    if(!enabled.load(std::memory_order_relaxed))return;
    battle_hse.retire();
    hse_gif::reset(false);
}

// True only for new observation-only seams. The existing body callbacks
// still go through the original desktop/pointer observer after this branch.
inline bool dispatch_battle_hse(const Cpu &c, at1_battle_pointer::Seam seam) noexcept {
    using at1_battle_pointer::Seam;
    const bool own=seam==Seam::hse_thunk_return||seam==Seam::hse_reserve_a||seam==Seam::hse_reserve_b;
    if(!enabled.load(std::memory_order_relaxed)||!frame_number)return own;
    auto &writer=battle_hse.writer;
    switch(seam){
    case Seam::body_enter: writer.actor_enter(c,frame_number()); break;
    case Seam::body_renderer: writer.renderer_enter(c,frame_number()); break;
    case Seam::hse_reserve_a: case Seam::hse_reserve_b: {
        const unsigned pc=seam==Seam::hse_reserve_a?0x12820c:0x1285c0;
        if(load<std::uint32_t>(PS2_RAM+pc)==0x25af00b0)writer.reserve(c,frame_number(),pc);
        else writer.clear();
        break;
    }
    case Seam::body_drawn: {
        BattleHsePacket packet;
        if(writer.finish(c,frame_number(),packet))battle_hse.remember(packet);
        break;
    }
    case Seam::hse_thunk_return: writer.clear(); break;
    default: break;
    }
    return own;
}

// Called only after the EE has joined. No live CPU, no GPU state and no guest
// resources are replayed. Existing raster presentation is the explicit fallback.
inline bool write_report(std::FILE *file) {
    if(!file)return false;
    Frame f;const bool available=latest(f);
    std::fprintf(file,"{\"format\":\"at1-scene-observation-v1\",\"replay_enabled\":false,\"interpolation_enabled\":false,\"fallback\":\"original-raster\",\"missing\":[\"background-draw\",\"slot0-draw\",\"camera-replay\",\"resource-lifetimes\",\"complete-GS-state\",\"actor-generations\"],\"begun\":%llu,\"completed\":%llu,\"rejected\":%llu,\"interrupted\":%llu,\"available\":%s",(unsigned long long)stats.begun,(unsigned long long)stats.completed,(unsigned long long)stats.rejected,(unsigned long long)stats.interrupted,available?"true":"false");
    const auto hex=[&](const auto &bytes){for(auto byte:bytes)std::fprintf(file,"%02x",unsigned(byte));};
    if(available){
        std::fprintf(file,",\"transaction\":%llu,\"source_frame\":%llu,\"table_unchanged\":%s,\"actor_positions_restored\":%s,\"context_before\":\"",(unsigned long long)f.transaction,(unsigned long long)f.source_frame,f.table_unchanged?"true":"false",f.actor_positions_restored?"true":"false");hex(f.context_before);
        std::fputs("\",\"origin_before\":\"",file);hex(f.origin_before);
        std::fputs("\",\"origin_after\":\"",file);hex(f.origin_after);
        std::fprintf(file,"\",\"origin_unchanged\":%s,\"actor_generation_identity_proven\":false,\"origin_source_address\":%u",f.origin_unchanged?"true":"false",kOriginAddress);
        std::fputs(",\"context_after\":\"",file);hex(f.context_after);std::fputs("\",\"actors\":[",file);
        bool comma=false;for(unsigned i=0;i<kActors;++i){const auto &actor=f.actors[i];if(!actor.source_address)continue;
            std::fprintf(file,"%s{\"slot\":%u,\"source_address\":%u,\"bytes\":\"",comma?",":"",i,actor.source_address);hex(actor.bytes);std::fputs("\"}",file);comma=true;}
        std::fprintf(file,"],\"sprite_packet_count\":%u,\"sprite_packet_rejected\":%u,\"sprite_packet_overflow\":%s,\"sprite_gpu_identity_proven\":false,\"sprite_packets\":[",f.sprite_count,f.sprite_rejected,f.sprite_overflow?"true":"false");
        for(unsigned i=0;i<f.sprite_count;++i){const auto &p=f.sprites[i];
            std::fprintf(file,"%s{\"actor_slot\":%u,\"actor_address\":%u,\"component_address\":%u,\"component_index\":%u,\"scratch_offset\":%u,\"packet\":\"",i?",":"",p.actor_slot,p.actor_address,p.component_address,p.component_index,p.scratch_offset);hex(p.packet);
            std::fputs("\",\"local_vertices\":\"",file);hex(p.local_vertices);
            std::fputs("\",\"projected_vertices\":\"",file);hex(p.projected_vertices);
            std::fputs("\",\"transform\":\"",file);hex(p.transform);
            std::fputs("\",\"view_projection\":\"",file);hex(p.view_projection);
            std::fputs("\",\"model_basis\":\"",file);hex(p.model_basis);
            std::fputs("\",\"projected_origin\":\"",file);hex(p.projected_origin);std::fputs("\"}",file);
        }
        std::fputc(']',file);
    }
    at1_scene_provenance::write_report(file);
    battle_hse.report(file);
    std::fputs("}\n",file);return !std::ferror(file);
}
}

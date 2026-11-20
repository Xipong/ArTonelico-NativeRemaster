#pragma once
// Opt-in evidence at the real scene draw wrapper. NOT a renderer or a claim of
// complete scene coverage. Own every sampled byte; never expose guest pointers
// as dereferenceable resources, change CPU/RAM, or replay a guest draw function.
#include "ps2/memory.hpp"
#include "at1_scene_provenance.hpp"
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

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
inline void configure(bool on, std::uint64_t (*number)() = nullptr) {
    // Host startup/shutdown only: never reconfigure beneath a running EE.
    enabled.store(on);
    at1_scene_provenance::configure(on);
    scene_registry_revision::configure(on);
    frame_number = number;
    active = have_retained = have_previous = false;
    pending = {}; retained = {}; previous = {}; stats = {};sprite_pending={};
}
// Same EE owner as scratch/DMAC invalidation. Keep the diagnostic counts,
// but never use endpoints (or a half-built sprite) across guest replacement.
inline void retire_for_guest_reset() {
    at1_scene_provenance::invalidate();
    if(!enabled.load(std::memory_order_relaxed))return;
    scene_registry_revision::configure(true);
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
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    if(sprite_pending.active)++pending.sprite_rejected;
    sprite_pending={};
    const unsigned sp=c.r[29].w[0], ptr=c.r[13].w[0], actor=c.r[20].w[0]-64u;
    if(g_watch_on||!pending_epoch||scratch_revision::snapshot80(0).epoch!=pending_epoch||!range(sp,352)||c.r[30].w[0]!=0xd01850||
       load<unsigned>(PS2_RAM+sp+296)!=0x1b5294||!range(actor,kActorBytes)||
       ptr<0x70000000u||ptr>0x70004000u-112u||(ptr&15)||
       (ptr&8191u)>8192-112||!source_matches()) {++pending.sprite_rejected;return;}
    bool found=false;for(const auto &a:pending.actors)found|=a.source_address==actor;
    if(!found){++pending.sprite_rejected;return;}
    sprite_pending={sp,actor,c.r[19].w[0],load<unsigned>(PS2_RAM+sp+208),ptr,c.r[30].w[0],true};
}
inline void sprite_end(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed)||!active||!sprite_pending.active)return;
    const auto owner=sprite_pending;sprite_pending={};
    if(g_watch_on||scratch_revision::snapshot80(0).epoch!=pending_epoch||c.r[29].w[0]!=owner.stack||c.r[20].w[0]!=owner.actor+64||
       c.r[30].w[0]!=owner.context||c.r[19].w[0]!=owner.component||c.r[12].w[0]!=owner.packet||
       load<unsigned>(PS2_RAM+owner.stack+296)!=0x1b5294||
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
    std::fputs("}\n",file);return !std::ferror(file);
}
}

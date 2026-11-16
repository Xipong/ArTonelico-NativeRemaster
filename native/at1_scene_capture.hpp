#pragma once
// Opt-in evidence at the real scene draw wrapper. NOT a renderer or a claim of
// complete scene coverage. Own every sampled byte; never expose guest pointers
// as dereferenceable resources, change CPU/RAM, or replay a guest draw function.
#include "ps2/memory.hpp"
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
    std::uint32_t source_address{}; // provenance only, never dereferenced by a consumer
    std::array<std::uint8_t, kActorBytes> bytes{};
};
struct Frame {
    std::uint64_t transaction{}, source_frame{};
    std::array<Actor, kActors> actors{};
    std::array<std::uint8_t, kContextBytes> context_before{}, context_after{};
    std::array<std::uint8_t,16> origin_before{}, origin_after{};
    bool table_unchanged{}, actor_positions_restored{}, origin_unchanged{};
};
struct Stats { std::uint64_t begun{}, completed{}, rejected{}, interrupted{}; };
// One EE producer owns pending state, the report reader receives a value copy.
// Size is fixed. There is no history queue, per-frame heap allocation or I/O.
inline std::atomic<bool> enabled{false};
inline std::uint64_t (*frame_number)() = nullptr; // set before EE startup
inline Frame pending, retained;
inline Stats stats;
inline std::uint32_t pending_sp{}, pending_ra{};
inline bool active{}, have_retained{};
inline std::mutex report_mutex;
inline void configure(bool on, std::uint64_t (*number)() = nullptr) {
    // Host startup/shutdown only: never reconfigure beneath a running EE.
    enabled.store(on);
    frame_number = number;
    active = have_retained = false;
    pending = {}; retained = {}; stats = {};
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
    pending={};pending.transaction=stats.begun;
    pending.source_frame=frame_number?frame_number():0;
    pending_sp=c.r[29].w[0];pending_ra=c.r[31].w[0];
    for(unsigned i=0;i<kActors;++i){
        auto &actor=pending.actors[i];actor.source_address=load<std::uint32_t>(PS2_RAM+0xd11e20+i*4);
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
inline void end(const Cpu &c) {
    if(!enabled.load(std::memory_order_relaxed)||!active)return;
    active=false;
    if(g_watch_on || c.r[29].w[0]!=pending_sp-16u ||
       load<std::uint32_t>(PS2_RAM+c.r[29].w[0]+8)!=pending_ra || !source_matches() ||
       (frame_number && frame_number()!=pending.source_frame)) {++stats.rejected;return;}
    pending.table_unchanged=true;pending.actor_positions_restored=true;
    for(unsigned i=0;i<kActors;++i){
        const auto &actor=pending.actors[i];
        const auto pointer=load<std::uint32_t>(PS2_RAM+0xd11e20+i*4);
        if(pointer!=actor.source_address){pending.table_unchanged=false;continue;}
        if(pointer && std::memcmp(actor.bytes.data()+96,PS2_RAM+pointer+96,16))pending.actor_positions_restored=false;
    }
    std::memcpy(pending.context_after.data(),PS2_RAM+0xd01850,kContextBytes);
    std::memcpy(pending.origin_after.data(),PS2_RAM+kOriginAddress,16);
    pending.origin_unchanged=pending.origin_before==pending.origin_after;
    std::lock_guard lock(report_mutex);
    retained=pending;have_retained=true;++stats.completed;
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
        std::fputc(']',file);
    }
    std::fputs("}\n",file);return !std::ferror(file);
}
}

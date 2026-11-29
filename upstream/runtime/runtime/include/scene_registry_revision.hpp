#pragma once
#include "at1_scene_source.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>


namespace ps2::scene_registry_revision {
// EE-thread-owned registry-write history, not a guest allocation-generation ID.
// Tracks even same-value writes: remove/reinsert must never become continuity.
constexpr std::uint32_t base=0xd11e20,slots=30;
struct Snapshot {std::uint64_t epoch{},revision{};bool operator==(const Snapshot&)const=default;};
inline std::atomic<bool> enabled{false};
inline std::array<std::uint64_t,slots> revisions{};
inline std::uint64_t epoch=1;
inline bool exhausted=false;
inline void configure(bool on) {
    enabled.store(false,std::memory_order_relaxed);
    if(epoch==std::numeric_limits<std::uint64_t>::max())exhausted=true;
    else ++epoch;
    revisions.fill(1);
    enabled.store(on&&!exhausted,std::memory_order_relaxed);
}
inline void written(std::uint32_t address,unsigned bytes) {
    const auto begin=ram_address::offset(address);
    if(!bytes || begin==ram_address::kSize)return;
    // Routed stores can reach the padding after RAM; it is not a wrap to the
    // start of guest RAM. Bulk writers publish their already admitted spans.
    if(bytes>ram_address::kSize-begin)bytes=ram_address::kSize-begin;
    if(scene_source::world_source_written(begin,bytes))
        if(const auto observer=scene_source::world_write_observer.load(std::memory_order_relaxed))
            observer(begin,bytes);
    const std::uint64_t a=begin,end=a+bytes;
    if(a>=base+slots*4||end<=base||!enabled.load(std::memory_order_relaxed))return;
    for(unsigned i=0;i<slots;++i)if(a<base+(i+1)*4&&end>base+i*4){
        if(revisions[i]==std::numeric_limits<std::uint64_t>::max()){
            exhausted=true;enabled.store(false,std::memory_order_relaxed);return;
        }
        ++revisions[i];
    }
}
inline Snapshot snapshot(unsigned slot) {
    if(!enabled.load(std::memory_order_relaxed)||exhausted||slot>=slots)return {};
    return {epoch,revisions[slot]};
}
}

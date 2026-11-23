#pragma once
#include "at1_atlas_dma.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>

#ifdef AT1_HSE_SHADOW
namespace ps2::at1_hse_shadow { void bank_written(std::uint32_t, std::uint32_t) noexcept; }
#endif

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
#ifdef AT1_HSE_SHADOW
    at1_hse_shadow::bank_written(address,bytes);
#endif
    atlas_dma::written(address,bytes);
    if(!enabled.load(std::memory_order_relaxed)||!bytes)return;
    // EE cached/uncached kernel aliases address the same physical RAM.
    const std::uint64_t a=address&0x1fffffffu,end=a+bytes;
    if(a>=base+slots*4||end<=base)return;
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

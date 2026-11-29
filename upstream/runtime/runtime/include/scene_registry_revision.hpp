#pragma once
#include "at1_scene_source.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <limits>


// Source ownership proofs share the EE store/DMA notification boundary with
// geometry. Only pages with a live or previously published proof are tracked;
// clean pages need one relaxed load, not a global atomic increment per store.
// A reset/restore advances world_epoch before any new guest consumer runs.
namespace ps2::ram_revision {
inline constexpr unsigned page_shift=12, page_count=(32u<<20)>>page_shift;
inline std::array<std::atomic<std::uint64_t>,page_count> pages{};
inline std::atomic<std::uint64_t> serial{1};
inline void written(std::uint32_t address,unsigned bytes) noexcept {
    constexpr unsigned ram_size=page_count<<page_shift;
    const auto physical=address&0x1fffffffu;
    if(!bytes || physical>=0x10000000u)return;
    const auto at=physical&(ram_size-1);
    std::uint64_t revision=0;
    const auto mark=[&](unsigned begin,unsigned count) {
        if(!count)return;
        const auto first=begin>>page_shift,last=(begin+count-1)>>page_shift;
        for(auto page=first;page<=last;++page) {
            auto old=pages[page].load(std::memory_order_relaxed);
            if(!old)continue;
            if(!revision)revision=serial.fetch_add(1,std::memory_order_relaxed)+1;
            while(old<revision && !pages[page].compare_exchange_weak(old,revision,
                std::memory_order_release,std::memory_order_relaxed)) {}
        }
    };
    if(bytes>=ram_size){mark(0,ram_size);return;}
    const auto first=std::min(bytes,ram_size-at);
    mark(at,first);mark(0,bytes-first);
}
inline std::uint64_t stamp(std::uint32_t address,std::size_t bytes,bool subscribe) noexcept {
    if(!bytes)return 1;
    if(address>=(32u<<20) || bytes>(32u<<20)-address)return 0;
    const auto last=(address+bytes-1)>>page_shift;
    std::uint64_t result=1;
    for(auto page=address>>page_shift;page<=last;++page) {
        auto value=pages[page].load(std::memory_order_acquire);
        if(!value && subscribe) {
            pages[page].compare_exchange_strong(value,1,std::memory_order_acq_rel);
            if(!value)value=1;
        }
        if(!value)return 0;
        result=std::max(result,value);
    }
    return result;
}
// The caller owns the expected bytes and resets the proof on publication of a
// new host resource. Source checks remain exact on first admission and after
// a real overlapping write; there is no unverified rendering branch.
struct Proof {
    std::uint32_t address{};
    std::size_t bytes{};
    std::uint64_t epoch{},revision{};
    template<class Verify>
    bool check(std::uint32_t at,std::size_t count,Verify verify) noexcept(noexcept(verify())) {
        const auto timeline=scene_source::world_epoch.load(std::memory_order_acquire);
        const auto before=stamp(at,count,true);
        if(before && epoch==timeline && revision==before && address==at && bytes==count)return true;
        revision=0;
        if(!before || !verify() || stamp(at,count,false)!=before ||
           scene_source::world_epoch.load(std::memory_order_acquire)!=timeline)return false;
        address=at;bytes=count;epoch=timeline;revision=before;
        return true;
    }
};
}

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
    ram_revision::written(address,bytes);
    if(scene_source::world_source_written(address,bytes))
        if(const auto observer=scene_source::world_write_observer.load(std::memory_order_relaxed))
            observer(address,bytes);
    // EE cached/uncached kernel aliases address the same physical RAM.
    const std::uint64_t a=address&0x1fffffffu,end=a+bytes;
    if(!bytes||a>=base+slots*4||end<=base||!enabled.load(std::memory_order_relaxed))return;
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

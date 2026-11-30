#pragma once
#include "at1_scene_source.hpp"
#include "source_memory_revision.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <limits>


namespace ps2::ram_write_pages {
inline constexpr unsigned shift=12, count=ram_address::kSize>>shift;
inline constexpr std::uint8_t world=1, registry=2, source=4, proof=8;
struct Page {
    alignas(std::atomic_ref<std::uint8_t>::required_alignment) std::uint8_t flags{};
};
// One hot-path byte load also sees generic proof subscriptions. Static code
// and descriptor watches are ready before RAM is installed on cold boot.
inline constinit std::array<Page,count> pages=[] {
    std::array<Page,count> flags{};
    const auto mark=[&](source_memory_revision::Range span) {
        for(unsigned page=span.begin>>shift,last=(span.end-1)>>shift;page<=last;++page)
            flags[page].flags=source;
    };
    // Stamp the few bound ranges once; an all-pages/all-ranges search also
    // needlessly exhausts Clang's default constant-evaluation budget.
    for(const auto range:source_memory_revision::code_ranges)mark(range.span);
    for(const auto range:source_memory_revision::data_ranges)mark(range.span);
    for(const auto table:source_memory_revision::descriptor_tables)mark(table.span());
    return flags;
}();
inline std::uint8_t load(unsigned page) noexcept {
    return std::atomic_ref(pages[page].flags).load(std::memory_order_relaxed);
}
inline void set(unsigned page,std::uint8_t flags,bool on) noexcept {
    std::atomic_ref slot(pages[page].flags);
    if(on)slot.fetch_or(flags,std::memory_order_relaxed);
    else slot.fetch_and(std::uint8_t(~flags),std::memory_order_relaxed);
}
}

// Source ownership proofs share the EE store/DMA notification boundary with
// geometry. Only pages with a live or previously published proof are tracked;
// clean pages need one relaxed load, not a global atomic increment per store.
// A reset/restore advances world_epoch before any new guest consumer runs.
namespace ps2::ram_revision {
inline constexpr unsigned page_shift=ram_write_pages::shift, page_count=ram_write_pages::count;
inline std::array<std::atomic<std::uint64_t>,page_count> pages{};
inline std::atomic<std::uint64_t> serial{1};
// Called for an admitted nonempty physical range.
inline void written_ram(std::uint32_t at,unsigned bytes) noexcept {
    const auto first=at>>page_shift,last=(at+bytes-1)>>page_shift;
    std::uint64_t revision=0;
    for(auto page=first;page<=last;++page) {
        auto old=pages[page].load(std::memory_order_relaxed);
        if(!old)continue;
        if(!revision)revision=serial.fetch_add(1,std::memory_order_relaxed)+1;
        while(old<revision && !pages[page].compare_exchange_weak(old,revision,
            std::memory_order_release,std::memory_order_relaxed)) {}
    }
}
inline void written(std::uint32_t address,unsigned bytes) noexcept {
    const auto at=ram_address::offset(address);
    if(!bytes || at==ram_address::kSize)return;
    written_ram(at,std::min(bytes,ram_address::kSize-at));
}
inline std::uint64_t stamp(std::uint32_t address,std::size_t bytes,bool subscribe) noexcept {
    if(!bytes)return 1;
    if(address>=ram_address::kSize || bytes>ram_address::kSize-address)return 0;
    const auto last=(address+bytes-1)>>page_shift;
    std::uint64_t result=1;
    for(auto page=address>>page_shift;page<=last;++page) {
        auto value=pages[page].load(std::memory_order_acquire);
        if(!value && subscribe) {
            ram_write_pages::set(page,ram_write_pages::proof,true);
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
constexpr unsigned registry_index=base>>ram_write_pages::shift;
static_assert(registry_index==(base+slots*4-1)>>ram_write_pages::shift);
inline void watch_world_page(unsigned page,bool on) noexcept {
    ram_write_pages::set(page,ram_write_pages::world,on);
}
inline void configure(bool on) {
    enabled.store(false,std::memory_order_relaxed);
    if(epoch==std::numeric_limits<std::uint64_t>::max())exhausted=true;
    else ++epoch;
    revisions.fill(1);
    on=on&&!exhausted;
    ram_write_pages::set(registry_index,ram_write_pages::registry,on);
    enabled.store(on,std::memory_order_relaxed);
}
[[gnu::noinline]] inline void notify(std::uint32_t a,unsigned bytes,std::uint8_t flags) {
    // RAM backing has final-store padding. It never aliases RAM at 0.
    bytes=std::min(bytes,ram_address::kSize-a);
    if(flags&ram_write_pages::proof)ram_revision::written_ram(a,bytes);
    if(flags&ram_write_pages::source)source_memory_revision::written(a,bytes);
    if(flags&ram_write_pages::world)
        if(const auto observer=scene_source::world_write_observer.load(std::memory_order_relaxed))
            observer(a,bytes);
    if(!(flags&ram_write_pages::registry))return;

    const auto end=std::uint64_t(a)+bytes;
    if(a>=base+slots*4||end<=base)return;
    const auto first=(std::max(a,base)-base)/4;
    const auto last=(std::min(end,std::uint64_t(base+slots*4))-base+3)/4;
    for(auto i=first;i<last;++i) {
        if(revisions[i]==std::numeric_limits<std::uint64_t>::max()){
            exhausted=true;
            ram_write_pages::set(registry_index,ram_write_pages::registry,false);
            enabled.store(false,std::memory_order_relaxed);
            return;
        }
        ++revisions[i];
    }
}
inline void written_ram(std::uint32_t a,unsigned bytes) {
    if(!bytes || a>=ram_address::kSize)return;
    constexpr auto shift=ram_write_pages::shift;
    const auto first=a>>shift;
    auto flags=ram_write_pages::load(first);
    if(bytes<=16) {
        // Even unaligned small stores can only reach one more page.
        const auto last=(a+bytes-1)>>shift;
        if(last!=first && last<ram_write_pages::count) [[unlikely]] flags|=ram_write_pages::load(last);
    } else {
        const auto end=a+std::min(bytes,ram_address::kSize-a);
        const auto last=(end-1)>>shift;
        for(auto page=first+1;page<=last;++page)flags|=ram_write_pages::load(page);
    }
    if(flags) [[unlikely]] notify(a,bytes,flags);
}
inline void written(std::uint32_t address,unsigned bytes) {
    // Normalize every alias using the same mapping as the EE store.
    written_ram(ram_address::offset(address),bytes);
}
inline Snapshot snapshot(unsigned slot) {
    if(!enabled.load(std::memory_order_relaxed)||exhausted||slot>=slots)return {};
    return {epoch,revisions[slot]};
}
}

#pragma once
#include "at1_scene_source.hpp"
#include "source_memory_revision.hpp"
#include <algorithm>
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
// EE RAM stores normally touch no native provenance. One page lookup
// gates all observers before any precise range checks or indirect calls.
constexpr std::uint8_t world_page=1,registry_page=2,source_page=4;
constexpr unsigned registry_index=base>>scene_source::world_page_shift;
static_assert(registry_index==(base+slots*4-1)>>scene_source::world_page_shift);
inline constinit std::array<std::uint8_t,scene_source::world_page_count> write_pages=[] {
    std::array<std::uint8_t,scene_source::world_page_count> pages{};
    for(unsigned page=0;page<pages.size();++page)
        if(source_memory_revision::watches_page(page))pages[page]=source_page;
    return pages;
}();
inline void watch_world_page(unsigned page,bool on) noexcept {
    if(on)write_pages[page]|=world_page;
    else write_pages[page]&=~world_page;
}
inline void configure(bool on) {
    enabled.store(false,std::memory_order_relaxed);
    if(epoch==std::numeric_limits<std::uint64_t>::max())exhausted=true;
    else ++epoch;
    revisions.fill(1);
    on=on&&!exhausted;
    if(on)write_pages[registry_index]|=registry_page;
    else write_pages[registry_index]&=~registry_page;
    enabled.store(on,std::memory_order_relaxed);
}
[[gnu::noinline]] inline void notify(std::uint32_t a,unsigned bytes,std::uint8_t flags) {
    if(flags&source_page)source_memory_revision::written(a,bytes);
    if(flags&world_page)
        if(const auto observer=scene_source::world_write_observer)observer(a,bytes);
    if(!(flags&registry_page))return;

    const auto end=std::uint64_t(a)+bytes;
    if(a>=base+slots*4||end<=base)return;
    const auto first=(std::max(a,base)-base)/4;
    const auto last=(std::min(end,std::uint64_t(base+slots*4))-base+3)/4;
    for(auto i=first;i<last;++i) {
        if(revisions[i]==std::numeric_limits<std::uint64_t>::max()){
            exhausted=true;
            write_pages[registry_index]&=~registry_page;
            enabled.store(false,std::memory_order_relaxed);
            return;
        }
        ++revisions[i];
    }
}
inline void written_ram(std::uint32_t a,unsigned bytes) {
    if(!bytes || a>=scene_source::world_ram_bytes)return;
    constexpr auto shift=scene_source::world_page_shift;
    const auto first=a>>shift;
    auto flags=write_pages[first];
    if(bytes<=16) {
        // Even unaligned small stores can only reach one more page.
        const auto last=(a+bytes-1)>>shift;
        if(last!=first && last<write_pages.size()) [[unlikely]] flags|=write_pages[last];
    } else {
        const auto end=std::min(std::uint64_t(a)+bytes,std::uint64_t(scene_source::world_ram_bytes));
        const auto last=unsigned(end-1)>>shift;
        for(auto page=first+1;page<=last;++page)flags|=write_pages[page];
    }
    if(flags) [[unlikely]] notify(a,bytes,flags);
}
inline void written(std::uint32_t address,unsigned bytes) {
    // EE cached/uncached kernel aliases may refer to the same physical RAM.
    written_ram(address&0x1fffffffu,bytes);
}
inline Snapshot snapshot(unsigned slot) {
    if(!enabled.load(std::memory_order_relaxed)||exhausted||slot>=slots)return {};
    return {epoch,revisions[slot]};
}
}

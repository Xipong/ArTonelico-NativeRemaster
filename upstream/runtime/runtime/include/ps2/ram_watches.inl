#pragma once

#include "source_memory_revision.hpp"

// Standalone fixtures have no RAM object to link. PLAYER keeps the page
// initializer and the full source catalogue in the RAM implementation.
#ifdef AT1_LINKED_RAM
#define AT1_WATCH_LINKAGE
#else
#define AT1_WATCH_LINKAGE inline
#endif

namespace ps2::ram_write_pages {
// One hot-path byte load also sees generic proof subscriptions. Static code
// and descriptor watches are ready before RAM is installed on cold boot.
AT1_WATCH_LINKAGE constinit std::array<Page,count> pages=[] {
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
}

namespace ps2::scene_registry_revision {
[[gnu::noinline]] AT1_WATCH_LINKAGE void notify(std::uint32_t a,unsigned bytes,std::uint8_t flags) {
    // RAM backing has final-store padding. It never aliases RAM at 0.
    bytes=std::min(bytes,ram_address::kSize-a);
    if(flags&ram_write_pages::proof)ram_revision::written_ram(a,bytes);
    if(flags&ram_write_pages::source)source_memory_revision::written(a,bytes);
    if(flags&ram_write_pages::world)
        if(const auto observer=scene_source::world_write_observer.load(std::memory_order_relaxed))
            observer(a,bytes);
}
}

#undef AT1_WATCH_LINKAGE

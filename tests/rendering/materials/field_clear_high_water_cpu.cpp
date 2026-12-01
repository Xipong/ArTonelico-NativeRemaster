// Scoped field-arena initialization: the zeroed prefix covers every lane the
// resolve of any later group in the same encoder can read, and no lane keeps a
// sample of another tag.
#include "field_clear_high_water.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using ps2::renderer::gpu::hw::field_clear::HighWater;

namespace {
constexpr std::uint64_t sample_bytes=8;
constexpr std::uint64_t arena_bytes=32u<<20;
constexpr std::uint64_t lane_count=arena_bytes/sample_bytes;

// Tag word of every 8-byte field sample. 0xdeadbeef marks an address that was
// never initialized, which the production shader could never produce.
constexpr std::uint32_t uninitialized=0xdeadbeefu;

struct Arena {
    std::vector<std::uint32_t> tags=std::vector<std::uint32_t>(lane_count,uninitialized);
    std::uint64_t zeroed{};
    unsigned clears{};

    // Apply the production plan, then gather this group's own samples.
    void gather(HighWater &cleared,std::uint64_t pixels,std::uint32_t tag) {
        assert(pixels<=lane_count);
        if (const auto range=cleared.admit(pixels*sample_bytes)) {
            assert(range.offset%sample_bytes==0 && range.bytes%sample_bytes==0);
            assert(range.offset+range.bytes<=arena_bytes);
            const auto first=range.offset/sample_bytes,last=first+range.bytes/sample_bytes;
            for (auto lane=first;lane<last;++lane) tags[lane]=0;
            zeroed+=range.bytes;
            ++clears;
        }
        for (std::uint64_t lane=0;lane<pixels;++lane) tags[lane]=tag;
    }

    // The resolve of this group accepts only its own tag; every other lane it
    // can read has to hold a zeroed sample.
    void resolve(std::uint64_t pixels,std::uint32_t tag) const {
        for (std::uint64_t lane=0;lane<pixels;++lane)
            assert(tags[lane]==tag || tags[lane]==0);
    }
};
}

int main() {
    // A fresh arena starts with no cleared prefix and admits the first range
    // from lane zero.
    {
        HighWater cleared;
        assert(cleared.cleared()==0);
        const auto first=cleared.admit(16*sample_bytes);
        assert(first && first.offset==0 && first.bytes==16*sample_bytes);
        assert(cleared.cleared()==16*sample_bytes);
        // Re-admitting the same footprint is free, and a smaller later group
        // is already covered.
        assert(!cleared.admit(16*sample_bytes));
        assert(!cleared.admit(7*sample_bytes));
        assert(cleared.cleared()==16*sample_bytes);
        // Only growth is cleared, and it starts where the previous one ended.
        const auto growth=cleared.admit(40*sample_bytes);
        assert(growth && growth.offset==16*sample_bytes && growth.bytes==24*sample_bytes);
        // A zero-footprint group never emits a clear.
        assert(!cleared.admit(0));
        // A restarted encoder cannot inherit another encoder's prefix.
        cleared.restart();
        assert(cleared.cleared()==0);
        const auto restart=cleared.admit(4*sample_bytes);
        assert(restart && restart.offset==0 && restart.bytes==4*sample_bytes);
        // The whole arena remains a legal single admission.
        HighWater full;
        const auto all=full.admit(arena_bytes);
        assert(all && all.offset==0 && all.bytes==arena_bytes && !full.admit(arena_bytes));
    }

    // One encoder, many groups with distinct tags. Every resolve sees only its
    // own samples even when the footprint shrinks, repeats or grows.
    {
        Arena arena;
        HighWater cleared;
        const std::array footprint{100u,4000u,4000u,1200u,8192u,8192u,500u,8192u,65536u,1u};
        unsigned tag=2;
        for (const auto pixels:footprint) {
            arena.gather(cleared,pixels,tag);
            arena.resolve(pixels,tag);
            // Nothing the previous group gathered may survive inside this
            // group's rectangle.
            for (std::uint64_t lane=0;lane<pixels;++lane)
                assert(arena.tags[lane]==tag);
            tag=tag>=255 ? 2 : tag+1;
        }
        // Four growth steps cover the 65536-pixel high water, i.e. 512 KiB for
        // the whole encoder instead of one 32 MiB clear per group.
        assert(arena.clears==4);
        assert(arena.zeroed==65536*sample_bytes);
        std::cout<<"scoped field clears cover every tag exactly\n";
    }

    // Tag wrap inside one encoder reuses tags, so lanes outside the current
    // footprint must already hold a zeroed or overwritten sample.
    {
        Arena arena;
        HighWater cleared;
        for (unsigned i=0;i<300;++i) {
            const auto pixels=std::uint64_t(2048+(i%3)*1024);
            const auto tag=2u+std::uint32_t(i%254);
            arena.gather(cleared,pixels,tag);
            arena.resolve(pixels,tag);
        }
        // Three growth steps reach the 4096-pixel high water of the run and
        // every later group reuses it.
        assert(arena.clears==3);
        assert(arena.zeroed==4096*sample_bytes);
        std::cout<<"wrapped tags stay inside the cleared prefix\n";
    }

    // A full-arena footprint leaves nothing to clear for the rest of the
    // encoder, and the plan never addresses past the arena.
    {
        Arena arena;
        HighWater cleared;
        arena.gather(cleared,lane_count,7);
        arena.resolve(lane_count,7);
        for (unsigned i=0;i<8;++i) {
            arena.gather(cleared,1024,8+i);
            arena.resolve(1024,8+i);
        }
        assert(cleared.cleared()==arena_bytes && arena.clears==1 && arena.zeroed==arena_bytes);
        std::cout<<"exhausted arena needs no further clears\n";
    }

    std::cout<<"field high water exact\n";
    return 0;
}

#pragma once

#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::resource_lifecycle_source {
// These callers retain their game/resource work after the native image and
// surface cutover. Their removed pool allocation, release and diagnostic calls
// exclusively owned physical VRAM addresses and are not resource lifetimes.
inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::resource_lifecycle;
    struct Span {unsigned first,last,hash;};
    static constexpr Span spans[]={
        {0x107b5c,0x107b64,0xcfed3a3e}, {0x1527d0,0x1527d8,0x55c05b34},
        {0x152b7c,0x152b84,0x41cbccaa}, {0x1537e4,0x15380c,0xd2aa9193},
        {0x154138,0x154140,0x41cbccaa}, {0x183d30,0x183d38,0x01af53ae},
        {0x2ce754,0x2ce78c,0xca1477a2}, {0x2cecc8,0x2cecd0,0x41cbccaa},
    };
    static_assert([] {
        for(const auto &span:spans) {
            if(!source_memory_revision::covers_code(proof,span.first,span.last-span.first))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
        for(const auto &span:spans) {
            unsigned hash=2166136261u;
            for(unsigned at=span.first;at<span.last;++at)hash=(hash^PS2_RAM[at])*16777619u;
            if(hash!=span.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native resource lifecycle source changed");
}
}

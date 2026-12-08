#pragma once

#include "at1_graphics_boot_source.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::graphics_sdk_source {
inline void require_source() {
    constexpr auto proof=source_memory_revision::Proof::graphics_sdk;
    struct Span {unsigned first,last,hash;};
    static constexpr Span spans[]{
        {0x14ce04,0x14cf30,0xb12d398c},
        {0x30c098,0x30c378,0xf3820e16},
        {0x14ef5c,0x14efe4,0xc902e06f},
        {0x335fb8,0x3360d0,0x63a40e88},
    };
    static_assert([] {
        for(const auto span:spans) {
            if(!source_memory_revision::covers_code(proof,span.first,span.last-span.first))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
        for(const auto span:spans) {
            unsigned hash=2166136261u;
            for(unsigned at=span.first;at<span.last;++at)hash=(hash^PS2_RAM[at])*16777619u;
            if(hash!=span.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native graphics source lifecycle changed");
}
} // namespace ps2::graphics_sdk_source

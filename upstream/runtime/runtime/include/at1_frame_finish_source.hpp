#pragma once

#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::frame_finish_source {
inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::frame_finish;
    struct Span {unsigned first,last,hash;};
    static constexpr Span spans[]={
        {0x106778,0x1067a0,0x300925b4},{0x10681c,0x10682c,0xc05ad107},
        {0x106a0c,0x106b6c,0x31f6fa52},{0x106b6c,0x106c68,0x84c662cf},
        {0x13a124,0x13a178,0x69613555},{0x14eea0,0x14eebc,0xccdd8b21},
        {0x183dc4,0x183dd4,0xbbbd1f49},{0x33dc68,0x33dd00,0xcb50aadd},
        {0x343450,0x343480,0xeeb7cf81},{0x343570,0x3436a8,0x69514afa},
    };
    static_assert([] {
        for(const auto &span:spans)
            if(!source_memory_revision::covers_code(proof,span.first,span.last-span.first))return false;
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
    }))throw std::runtime_error("Frame cadence source changed");
}
[[noreturn]] inline void retired() {
    throw std::runtime_error("Retired frame graphics continuation has no native owner");
}
}

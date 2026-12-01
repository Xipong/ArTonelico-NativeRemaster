#pragma once

#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::frame_finish_source {
inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::frame_finish;
    struct Span {unsigned first,last,hash;};
    static constexpr Span spans[]={{0x106a0c,0x106b50,0xea244083},
                                   {0x106b6c,0x106c68,0x84c662cf}};
    static_assert(source_memory_revision::covers_code(proof,spans[0].first,spans[0].last-spans[0].first));
    static_assert(source_memory_revision::covers_code(proof,spans[1].first,spans[1].last-spans[1].first));
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[] {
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

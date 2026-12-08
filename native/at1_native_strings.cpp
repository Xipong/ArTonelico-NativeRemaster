#include "at1_native_strings.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <cstring>

namespace ps2::at1_native_strings {
namespace {
constexpr std::uint64_t ones=0x0101010101010101ull, high=0x8080808080808080ull;
bool instructions(unsigned pc, const unsigned *words, unsigned count) {
    const auto *code = ram_access_range(pc, count * sizeof(*words));
    for (unsigned i = 0; i < count; ++i) {
        unsigned value;
        std::memcpy(&value, code + i * sizeof(value), sizeof(value));
        if (value != words[i]) return false;
    }
    return true;
}
constexpr unsigned byte_words[]{0x80820000,0,0,0,0,0x5440fffa,0x24840001};
constexpr unsigned word_words[]{0xdca20000,0x00021827,0x0046102f,0x00431024,0x00441024,0x5040fffa,0x24a50008};
constexpr unsigned vector_words[]{0x78a20000,0x70021ce9,0x70481248,0x70431489,0x70492489,0x70861ba9,0x00641825,0x5060fff8,0x24a50010};
constexpr unsigned vector_cost = 9;
// Safe prefix for a speculative scan that can end before its maximum extent.
inline std::size_t uncontended_prefix(std::uint32_t at, std::size_t bytes) {
    if (!deferred_ram::pending.load(std::memory_order_relaxed)) return bytes;
    const auto &writes = deferred_ram::writes;
    if (!writes || writes->empty())
        throw std::logic_error("guest RAM observation crossed its EE owner");
    if(!deferred_ram::bounds.intersects(at,bytes))return bytes;
    for (const auto &write : *writes) {
        if (at >= std::uint64_t(write.at) + write.bytes) continue;
        bytes = std::min(bytes, write.at > at ? std::size_t(write.at - at) : std::size_t{0});
        if (!bytes) break;
    }
    return bytes;
}
unsigned skip_nonzero(Cpu &c,unsigned stride) {
    if(c.budget<7 || (stride!=1 && stride!=8 && stride!=16))return 0;
    const auto pointer=c.r[stride==1?4:5].d[0];
    if(!pointer || pointer>=kRamSize || (pointer&(stride-1)))return 0;
    if(stride==1 && !instructions(0x3d7178,byte_words,7))return 0;
    if(stride==8 && (c.r[6].d[0]!=ones || c.r[4].d[0]!=high ||
        !instructions(0x3d7158,word_words,7)))return 0;
    if(stride==16 && (c.r[0].d[0] || c.r[0].d[1] ||
        c.r[8].d[0]!=ones || c.r[8].d[1]!=ones || c.r[9].d[0]!=high || c.r[9].d[1]!=high ||
        !instructions(0x3d70dc,vector_words,9)))return 0;
    const unsigned cost=stride==16?vector_cost:7;
    const auto bound = std::min({256u, unsigned(c.budget)/cost, unsigned(kRamSize-pointer)/stride});
    // A speculative bulk scan must not wait on a pending write past the NUL.
    // The following guest-width load observes it if the loop gets that far.
    const auto limit = uncontended_prefix(static_cast<std::uint32_t>(pointer), bound * stride) / stride;
    if(!limit)return 0;
    const auto *start = ram_access_range(static_cast<std::uint32_t>(pointer), limit * stride);
    const auto *zero=static_cast<const std::uint8_t*>(std::memchr(start,0,limit*stride));
    const unsigned chunks=zero?unsigned(zero-start)/stride:limit;
    if(!chunks)return 0;
    const auto bytes=chunks*stride;
    if(stride==1){
        c.r[2].sd[0]=static_cast<std::int8_t>(start[bytes-1]);
        c.r[4].sd[0]=static_cast<std::int32_t>(pointer+bytes);
    } else if(stride==8){
        std::uint64_t last;std::memcpy(&last,start+bytes-8,8);
        c.r[3].d[0]=~last;c.r[2].d[0]=0;
        c.r[5].sd[0]=static_cast<std::int32_t>(pointer+bytes);
    } else {
        // Reproduce only the final admitted iteration's register results using
        // the same host MMI helpers as AOT. Earlier complete chunks are scanned
        // by the host byte library, not replayed as instruction bodies.
        std::memcpy(&c.r[2],start+bytes-16,16);
        mmi::pnor(c.r[3],c.r[0],c.r[2]);mmi::psubb(c.r[2],c.r[2],c.r[8]);
        mmi::pand(c.r[2],c.r[2],c.r[3]);mmi::pand(c.r[4],c.r[2],c.r[9]);
        mmi::pcpyud(c.r[3],c.r[4],c.r[6]);c.r[3].d[0]|=c.r[4].d[0];
        c.r[5].sd[0]=static_cast<std::int32_t>(pointer+bytes);
    }
    c.budget-=static_cast<int>(chunks*cost);
    return chunks;
}

bool pause(Cpu &c, unsigned pc) {
    if (c.budget < 0 && preempt(c)) {
        c.pc = pc | kUnwind;
        return true;
    }
    return false;
}
}

void length(Cpu &c, Continuation continuation) {
    switch (continuation) {
    case Continuation::Entry: break;
    case Continuation::Vector: goto vector_loop;
    case Continuation::Word: goto word_loop;
    case Continuation::Byte: goto byte_loop;
    }

    c.r[2].d[0] = c.r[4].d[0] & 7u;
    c.budget -= 3;
    c.r[7].d[0] = c.r[4].d[0];
    if (c.r[2].d[0]) goto byte_loop;
    c.r[3].d[0] = c.r[4].d[0] & 15u;
    c.r[2].d[0] = ones;
    c.budget -= 9;
    c.r[5].d[0] = c.r[4].d[0];
    if (c.r[3].d[0]) goto word_setup;

    ld128(c.r[5].w[0] & ~15u, c.r[3]);
    mmi::pcpyld(c.r[8], c.r[2], c.r[2]);
    c.r[4].d[0] = high;
    mmi::psubb(c.r[2], c.r[3], c.r[8]);
    mmi::pnor(c.r[3], c.r[0], c.r[3]);
    mmi::pcpyld(c.r[9], c.r[4], c.r[4]);
    mmi::pand(c.r[2], c.r[2], c.r[3]);
    mmi::pand(c.r[2], c.r[2], c.r[9]);
    mmi::pcpyud(c.r[3], c.r[2], c.r[8]);
    c.r[6].d[0] = c.r[3].d[0] | c.r[2].d[0];
    c.budget -= 17;
    if (c.r[6].d[0]) {
        c.r[4].d[0] = c.r[5].d[0];
        goto byte_loop;
    }
    c.r[5].sd[0] = static_cast<std::int32_t>(c.r[5].w[0] + 16u);
    c.budget -= 1;

vector_loop:
    for (;;) {
        skip_nonzero(c, 16);
        ld128(c.r[5].w[0] & ~15u, c.r[2]);
        mmi::pnor(c.r[3], c.r[0], c.r[2]);
        mmi::psubb(c.r[2], c.r[2], c.r[8]);
        mmi::pand(c.r[2], c.r[2], c.r[3]);
        mmi::pand(c.r[4], c.r[2], c.r[9]);
        mmi::pcpyud(c.r[3], c.r[4], c.r[6]);
        c.r[3].d[0] |= c.r[4].d[0];
        c.budget -= vector_cost;
        if (c.r[3].d[0]) break;
        c.r[5].sd[0] = static_cast<std::int32_t>(c.r[5].w[0] + 16u);
        if (pause(c, 0x3d70dc)) return;
    }
    c.budget -= 2;
    c.r[4].d[0] = c.r[5].d[0];
    goto byte_loop;

word_setup:
    c.r[3].d[0] = ld64(c.r[5].w[0]);
    c.r[4].d[0] = high;
    c.r[2].d[0] = c.r[3].d[0] - c.r[2].d[0];
    c.r[3].d[0] = ~c.r[3].d[0];
    c.r[2].d[0] &= c.r[3].d[0];
    c.r[2].d[0] &= c.r[4].d[0];
    c.budget -= 13;
    if (c.r[2].d[0]) {
        c.r[4].d[0] = c.r[5].d[0];
        goto byte_loop;
    }
    c.r[6].d[0] = ones;
    c.r[5].sd[0] = static_cast<std::int32_t>(c.r[5].w[0] + 8u);
    c.budget -= 7;

word_loop:
    for (;;) {
        skip_nonzero(c, 8);
        c.r[2].d[0] = ld64(c.r[5].w[0]);
        c.r[3].d[0] = ~c.r[2].d[0];
        c.r[2].d[0] -= c.r[6].d[0];
        c.r[2].d[0] &= c.r[3].d[0];
        c.r[2].d[0] &= c.r[4].d[0];
        c.budget -= 7;
        if (c.r[2].d[0]) break;
        c.r[5].sd[0] = static_cast<std::int32_t>(c.r[5].w[0] + 8u);
        if (pause(c, 0x3d7158)) return;
    }
    c.r[4].d[0] = c.r[5].d[0];
    c.budget -= 1;

byte_loop:
    for (;;) {
        skip_nonzero(c, 1);
        c.r[2].sd[0] = static_cast<std::int8_t>(ld8(c.r[4].w[0]));
        c.budget -= 7;
        if (!c.r[2].d[0]) break;
        c.r[4].sd[0] = static_cast<std::int32_t>(c.r[4].w[0] + 1u);
        if (pause(c, 0x3d7178)) return;
    }
    c.budget -= 2;
    const auto caller = c.r[31].w[0];
    c.r[2].sd[0] = static_cast<std::int32_t>(c.r[4].w[0] - c.r[7].w[0]);
    c.pc = caller;
}
}

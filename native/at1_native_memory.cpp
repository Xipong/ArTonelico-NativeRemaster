#include "at1_native_memory.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <cstring>
namespace ps2::at1_native_memory {
unsigned fill_blocks(Cpu &c) {
    if(c.budget<7)return 0;
    const auto pointer=c.r[7].d[0],remaining=c.r[6].d[0];
    // Keep code/low-memory destinations on the routed store path. The upper
    // boundary includes the pinned retail text/init/fini/VU-code sections.
    if(pointer<0x3e6d30 || pointer>=kRamSize || (pointer&15) ||
       remaining<64 || remaining>kRamSize-pointer)return 0;
    constexpr unsigned words[]{0x7ce80000,0x24c6ffe0,0x24e70010,0x2cc20020,0x7ce80000,0x1040fffa,0x24e70010};
    for(unsigned i=0;i<7;++i){unsigned value;std::memcpy(&value,PS2_RAM+0x3d5bb8+i*4,4);if(value!=words[i])return 0;}
    const unsigned byte=c.r[8].b[0];
    for(unsigned i=1;i<16;++i)if(c.r[8].b[i]!=byte)return 0;
    const unsigned chunks=std::min({256u,unsigned(c.budget)/7,unsigned((remaining-32)/32)});
    if(!chunks)return 0;
    const unsigned bytes=chunks*32;
    fill_ram(unsigned(pointer),byte,bytes);
    c.r[6].sd[0]=static_cast<std::int32_t>(remaining-bytes);
    c.r[7].sd[0]=static_cast<std::int32_t>(pointer+bytes);
    c.r[2].d[0]=0;
    c.budget-=static_cast<int>(chunks*7);
    return chunks;
}

namespace {
bool suspend(Cpu &c, Continuation next) {
    if (c.budget < 0 && preempt(c)) {
        c.pc = static_cast<unsigned>(next) | kUnwind;
        return true;
    }
    return false;
}

bool fill_vector_loop(Cpu &c) {
    for (;;) {
        fill_blocks(c);
        // Both stores belong to this iteration. In particular the second
        // store precedes the budget charge and the branch's pointer advance;
        // a mapped destination can observe that ordering.
        st128(c.r[7].w[0] & ~15u, c.r[8]);
        c.r[6].sd[0] = static_cast<std::int32_t>(c.r[6].w[0] - 32u);
        c.r[7].sd[0] = static_cast<std::int32_t>(c.r[7].w[0] + 16u);
        c.r[2].d[0] = c.r[6].d[0] < 32u;
        st128(c.r[7].w[0] & ~15u, c.r[8]);
        c.budget -= 7;
        c.r[7].sd[0] = static_cast<std::int32_t>(c.r[7].w[0] + 16u);
        if (c.r[2].d[0]) return true;
        if (suspend(c, Continuation::Vectors)) return false;
    }
}

bool fill_word_tail(Cpu &c, bool stored) {
    for (;;) {
        if (stored) {
            c.r[6].sd[0] = static_cast<std::int32_t>(c.r[6].w[0] - 8u);
            c.r[7].sd[0] = static_cast<std::int32_t>(c.r[7].w[0] + 8u);
            c.r[2].d[0] = c.r[6].d[0] < 8u;
            c.budget -= 3;
        }
        c.budget -= 4;
        if (c.r[2].d[0]) {
            c.r[3].d[0] = c.r[7].d[0];
            --c.budget;
            return true;
        }
        // This branch-likely delay slot is already visible at WordStored.
        st64(c.r[7].w[0], c.r[3].d[0]);
        if (suspend(c, Continuation::WordStored)) return false;
        stored = true;
    }
}

// The retail unaligned branch uses one byte store per seven EE cycles,
// including for large fills. Keep the final iteration and every scheduler
// poll in the byte loop. Ordinary unwatched RAM in between has no observable
// intermediate stores.
void fill_byte_prefix(Cpu &c) {
    const auto address = c.r[3].w[0];
    const auto remaining = c.r[6].w[0]; // Original counter is already decremented.
    if (!remaining || c.budget < 7 || address >= kRamSize ||
        c.r[2].d[0] != UINT64_MAX) return;
    const auto bytes = std::min({remaining, static_cast<unsigned>(c.budget) / 7, kRamSize - address});
    const auto last_page = (address + bytes - 1) >> ram_write_pages::shift;
    for (auto page = address >> ram_write_pages::shift; page <= last_page; ++page)
        if (ram_write_pages::load(page)) return;

    fill_ram(address, c.r[5].b[0], bytes);
    c.r[3].sd[0] = static_cast<std::int32_t>(address + bytes);
    c.r[6].sd[0] = static_cast<std::int32_t>(remaining - bytes);
    c.budget -= static_cast<int>(bytes * 7);
}

void finish_bytes(Cpu &c, bool resumed) {
    if (!resumed) {
        c.r[2].sd[0] = static_cast<std::int32_t>(0xffff0000u);
        c.r[6].sd[0] = static_cast<std::int32_t>(c.r[6].w[0] - 1u);
        c.r[2].d[0] |= 65535u;
        c.budget -= 5;
        resumed = c.r[6].d[0] != c.r[2].d[0];
        if (resumed) {
            c.r[2].sd[0] = static_cast<std::int32_t>(0xffff0000u);
            c.r[2].d[0] |= 65535u;
            c.budget -= 2;
        }
    }
    if (resumed) {
        fill_byte_prefix(c);
        for (;;) {
            st8(c.r[3].w[0], static_cast<std::uint8_t>(c.r[5].w[0]));
            c.r[6].sd[0] = static_cast<std::int32_t>(c.r[6].w[0] - 1u);
            c.r[3].sd[0] = static_cast<std::int32_t>(c.r[3].w[0] + 1u);
            c.budget -= 7;
            if (c.r[6].d[0] == c.r[2].d[0]) break;
            if (c.budget < 0) {
                if (suspend(c, Continuation::Bytes)) return;
                fill_byte_prefix(c);
            }
        }
    }
    c.budget -= 2;
    const auto caller = c.r[31].w[0];
    c.r[2].d[0] = c.r[4].d[0];
    c.pc = caller;
}
}

void fill(Cpu &c, Continuation from) {
    if (from == Continuation::Bytes) {
        finish_bytes(c, true);
        return;
    }
    if (from == Continuation::WordStored) {
        if (fill_word_tail(c, true)) finish_bytes(c, false);
        return;
    }
    if (from == Continuation::Entry) {
        c.r[2].d[0] = c.r[6].d[0] < 8u;
        c.budget -= 3;
        c.r[3].d[0] = c.r[4].d[0];
        if (c.r[2].d[0]) { finish_bytes(c, false); return; }
        c.r[2].d[0] = c.r[4].d[0] & 15u;
        c.budget -= 3;
        c.r[7].d[0] = c.r[4].d[0];
        if (c.r[2].d[0]) { finish_bytes(c, false); return; }
        c.r[9].d[0] = c.r[5].d[0] & 255u;
        c.r[10].d[0] = c.r[6].d[0] < 32u;
        c.r[8].d[0] = c.r[9].d[0];
        c.r[3].d[0] = c.r[8].d[0] << 8;
        c.r[8].d[0] = c.r[3].d[0] | c.r[9].d[0];
        mmi::pcpyh(c.r[3], c.r[8]);
        c.budget -= 8;
        c.r[2].d[0] = c.r[6].d[0] < 8u;
        if (c.r[10].d[0]) {
            if (fill_word_tail(c, false)) finish_bytes(c, false);
            return;
        }
        mmi::pcpyld(c.r[8], c.r[3], c.r[3]);
        --c.budget;
    }
    if (!fill_vector_loop(c)) return;
    c.budget -= 2;
    c.r[2].d[0] = c.r[6].d[0] < 8u;
    if (fill_word_tail(c, false)) finish_bytes(c, false);
}
}

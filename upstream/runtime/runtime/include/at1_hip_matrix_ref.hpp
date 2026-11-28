#pragma once

#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_scene_lists::hip_shape {

// SDK 0x32EDB8's terminal VIF REF writer (return from the original allocator
// at 0x32EE44). The REF addresses the live matrix; the existing DMA/VIF owner
// still reads it at transfer time. No projection, new transfer or replay here.
inline void write_matrix_ref(Cpu &c) {
    constexpr std::uint32_t double_buffer = 0xa80000+14168;
    constexpr std::uint32_t unpack_config = 0x8c0000-7352;
    auto &r=c.r;
    const auto active_packet=r[17].w[0]+14096u;
    const auto count=r[16].w[0];
    // The allocator returns UNPACK NUM in v0 ($2); the old body copied it
    // into a2 ($6) before clearing v0 for the return value.
    const auto shifted_count=r[2].w[0]<<16;
    const bool tops=ld32(double_buffer)!=0;
    const auto packet=ld32(active_packet);
    c.budget-=5;

    // DMA REF tag, with STCYCL and UNPACK in its TTE lanes. Do not combine
    // the four stores or latch the config: the source re-reads the live
    // writer/IRQ words around them, and stores retain memory hooks/revisions.
    st32(ld32(packet+8),0x30000000u | count);
    const auto format=(ld32(unpack_config)|0x60u)<<24;
    const auto live_packet=ld32(active_packet);
    const auto cursor=ld32(live_packet+8);
    const auto toggles=tops ? 0x8000u : 0u;
    if(tops) {
        set32(r[6],shifted_count|toggles);
        set32(r[7],cursor);
        set32(r[8],live_packet);
        set32(r[9],unpack_config);
    } else {
        set32(r[6],cursor);
        set32(r[7],live_packet);
        set32(r[8],unpack_config);
    }
    st32(cursor+4,r[18].w[0]&0x7fffffffu);
    st32(cursor+8,0x01000101u | (ld32(unpack_config+4)<<31));
    const auto unpack=r[19].w[0] | (ld32(unpack_config+4)<<31) | shifted_count | toggles | format;
    if(tops) c.budget-=30; // final store is the branch delay slot
    st32(cursor+12,unpack);
    if(!tops) c.budget-=28;

    set32(r[3],ld32(active_packet));
    r[2].d[0]=0;
    set32(r[4],ld32(r[3].w[0]+8)+16u);
    set32(r[5],ld32(r[3].w[0]+12)-1u);
    st32(r[3].w[0]+8,r[4].w[0]);
    st32(r[3].w[0]+12,r[5].w[0]);
    r[31].d[0]=ld64(r[29].w[0]+64);
    c.budget-=9;
}

} // namespace ps2::at1_scene_lists::hip_shape

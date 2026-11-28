#pragma once

#include "at1_scene_source.hpp"
#include "ps2/memory.hpp"
#include <bit>
#include <optional>

namespace ps2::at1_battle_particle_binding {

// Exact 161DA8 pool and 162954 emitter layouts. These addresses name source
// allocations only; the scene consumer receives owned matrices and values.
inline constexpr std::uint32_t pool_offset=0x10000, record_bytes=192;
struct PoolSlot { std::uint32_t pool,record,countdown; };
inline bool ram_span(std::uint64_t address,std::uint32_t bytes,std::uint32_t alignment=4) noexcept {
    return address && !(address&(alignment-1)) && bytes<=kRamSize && address<=kRamSize-bytes;
}
inline std::optional<PoolSlot> pool_slot(std::uint64_t pool,std::uint64_t index) noexcept {
    if(!ram_span(pool,56) || index>=ld32(pool+8))return {};
    const auto counters=ld32(pool),records=ld32(pool+4);
    const auto counter=std::uint64_t(counters)+4*index,record=std::uint64_t(records)+record_bytes*index;
    if(!ram_span(counter,4) || !ram_span(record,record_bytes,16))return {};
    return PoolSlot{static_cast<unsigned>(pool),static_cast<unsigned>(record),static_cast<unsigned>(counter)};
}
inline std::optional<PoolSlot> source_slot(unsigned record,unsigned pool) noexcept {
    if(!ram_span(pool,56) || !ram_span(record,record_bytes,16))return {};
    const auto first=ld32(pool+4);
    if(record<first || (record-first)%record_bytes)return {};
    const auto slot=pool_slot(pool,(record-first)/record_bytes);
    return slot && slot->record==record ? slot : std::nullopt;
}
inline std::optional<PoolSlot> spawning_slot(const Cpu &c) noexcept {
    const auto sp=c.r[29].d[0];
    if(!ram_span(sp,52,16))return {};
    const auto pool=ld32(sp+48);
    if(!ram_span(pool,56))return {};
    const auto slot=pool_slot(pool,ld32(pool+12));
    return slot && slot->record==c.r[20].d[0] && slot->countdown==c.r[15].d[0] ? slot : std::nullopt;
}
inline std::optional<PoolSlot> updating_slot(const Cpu &c) noexcept {
    const auto slot=pool_slot(c.r[21].d[0],c.r[18].d[0]);
    return slot && slot->record==c.r[16].d[0] ? slot : std::nullopt;
}

// 163460 runs before the center is projected for the transparent sort, and
// before 162878 advances position. The untouched graphics lane at +160 keeps
// that original center and its pool owner in guest state. None of the pinned
// simulation, sorter or material readers uses +160..175; the old draw reads
// only +176..191. Saving during a later texture upload therefore retains the
// same source center without a host-only pending geometry map.
inline std::optional<PoolSlot> retained_slot(unsigned record) noexcept {
    if(!ram_span(record,record_bytes,16))return {};
    return source_slot(record,ld32(record+172));
}
inline scene_source::Vector retained_position(unsigned record) noexcept {
    return {std::bit_cast<float>(ld32(record+160)),std::bit_cast<float>(ld32(record+164)),
            std::bit_cast<float>(ld32(record+168)),1.f};
}
inline bool source_caller(const Cpu &c) noexcept {
    const auto sp=c.r[29].w[0];
    if(!ram_span(sp,128,16))return false;
    const auto ret=ld64(sp+104);
    const auto record=c.r[17].w[0],writer=c.r[16].w[0];
    if(!ram_span(record,record_bytes,16) || !ram_span(writer,104,8) || ld64(sp+64)!=record)return false;
    return (ret==0x12f950 && ld64(sp+112)==0x12f230 && ld64(sp+72)==writer) ||
           (ret==0x163658 && ld64(sp+72)==record && ld64(sp+80)==writer);
}
} // namespace ps2::at1_battle_particle_binding

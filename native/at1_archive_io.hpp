#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"

namespace ps2 {
struct Cpu;
namespace state { class Stream; }
namespace at1_archive_io {
// Row addresses are part of the retail borrower ABI. Only the build-time index is sorted.
struct PackedMember { std::uint32_t name, row, pack; };
struct ResourceSource { std::uint32_t root_name, member_row; bool compressed; };
ResourceSource resolve(std::span<const PackedMember> members, std::uint32_t logical_name);
// Best effort: prepare the resolved root and repeatedly witnessed successors.
void warm_source(std::uint32_t root_name) noexcept;
void warm_battle_resources() noexcept;
void lookup_packed(Cpu &, std::span<const PackedMember> members, std::uint32_t name, std::uint32_t out);
void lookup(Cpu &);
void transfer(Cpu &);
// Original DVCI device callback at 0x3B3550 advances the CRI drive queue.
void service_device();
bool busy();
bool poll();
inline bool poll_source(Cpu &cpu) {
    if (!poll()) return false;
    cpu.r[2].d[0] = 1;
    return true;
}
inline std::uint32_t busy_source() { return busy() ? 1u : ld32(0x40bd1c); }
template<class FindCache> unsigned transfer_source(Cpu &cpu, FindCache find_cache) {
    cpu.r[19].d[0] = cpu.r[2].d[0];
    if (!cpu.r[19].w[0]) return 0x102bd0;
    cpu.r[14].d[0] = cpu.r[19].d[0];
    if (!ld32(cpu.r[29].w[0] + 48u)) return 0x102be4;
    cpu.r[4].d[0] = cpu.r[20].d[0];
    cpu.budget -= 2;
    return find_cache() ? 0x102a88 : 0;
}
void wait();
void reset();
void source_state(state::Stream &);
}
}

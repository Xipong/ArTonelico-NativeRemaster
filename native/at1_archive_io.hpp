#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace ps2 {
struct Cpu;
namespace state { class Stream; }
namespace at1_archive_io {
// Row addresses are part of the retail borrower ABI. Only the build-time index is sorted.
struct PackedMember { std::uint32_t name, row, pack; };
struct ResourceSource { std::uint32_t root_name, member_row; bool compressed; };
ResourceSource resolve(std::span<const PackedMember> members, std::uint32_t logical_name);
void lookup_packed(Cpu &, std::span<const PackedMember> members, std::uint32_t name, std::uint32_t out);
void lookup(Cpu &);
void transfer(Cpu &);
// Original DVCI device callback at 0x3B3550 advances the CRI drive queue.
void service_device();
bool busy();
bool poll();
void wait();
void reset();
void source_state(state::Stream &);
}
}

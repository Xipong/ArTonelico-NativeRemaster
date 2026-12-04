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
const PackedMember *find_packed(std::span<const PackedMember> members, std::string_view name);
void lookup_packed(Cpu &, std::span<const PackedMember> members, std::uint32_t name, std::uint32_t out);
void lookup(Cpu &);
void transfer(Cpu &);
bool busy();
bool poll();
void wait();
void reset();
void source_state(state::Stream &);
}
}

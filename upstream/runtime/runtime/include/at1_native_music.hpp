#pragma once
#include <array>
#include <cstdint>
#include <iosfwd>
#include <span>
#include <string_view>
#include "ps2/cpu.hpp"

namespace ps2::at1_native_music {
inline constexpr std::string_view retail_sha256 = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
inline constexpr std::size_t trace_capacity = 2048;
struct HandleSnapshot {
    std::uint32_t address{};
    std::array<std::uint8_t, 200> raw{}; // source CRI handle stride, no guessed DTO
    bool valid{};
};
struct Event {
    std::uint64_t ordinal{};
    std::uint32_t pc{}, cri_tick_raw{};
    std::int32_t budget{};
    std::array<std::uint32_t, 32> registers{};
    std::array<HandleSnapshot, 4> game_handles{};
    HandleSnapshot argument_handle{};
    std::array<std::uint32_t, 2> time_outputs{};
    std::array<bool, 2> time_output_valid{};
};
struct Stats { std::uint64_t observed{}, dropped{}; std::size_t retained{}; bool enabled{}; };
// Caller supplies the ACTUALLY VERIFIED boot ELF digest, not an environment
// assertion. Call configure/disable/read only while EE execution is stopped.
// Fixed memory; poll-only coalescing/sampling and a control reserve. Explicit
// loss counters; no disk/audio/device I/O. Controls are never coalesced/sampled.
bool configure_trace(std::string_view verified_boot_elf_sha256);
void disable_trace();
Stats trace_stats();
std::span<const Event> trace_events();
// Serialize only after EE is stopped; stream/file lifetime belongs to caller.
// Loss is explicit. A full buffer is NOT a complete cue contract witness.
void write_trace_json(std::ostream &);
// Always passive: never edits CPU, guest RAM, budget, PC, status or audio.
// Direct label hooks are required: dispatcher-only interception misses AOT calls.
void observe(const Cpu &, std::uint32_t pc);
}

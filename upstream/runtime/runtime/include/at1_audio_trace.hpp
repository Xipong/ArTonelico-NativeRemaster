#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <span>
#include <string_view>

namespace ps2 { struct Cpu; }
namespace ps2::at1_native_music {
// Passive diagnostic API. No Cpu layout, ADX decoder, replacement provider, or device ownership.
inline constexpr std::size_t trace_capacity = 2048;
struct HandleSnapshot {
    std::uint32_t address{};
    std::array<std::uint8_t, 200> raw{}; // source CRI handle stride, no guessed DTO
    bool valid{};
};
// Owner-supplied scalar diagnostics, sampled only for retained events.
// SoundPipe position is nominal input position, NOT the DAC's audible clock.
struct ClockSnapshot {
    std::uint64_t ee_ticks{}, video_frame{};
    std::uint64_t accepted_frames{}, dropped_frames{}, played_frames{}, silence_frames{}, dry_events{};
    std::uint64_t source_position_frames{};
    bool timeline_valid{}, pipe_valid{};
    std::uint64_t adma_epoch{}, adma_iop_cycles{}, spu_output_frames{}, spu_sink_frames{};
    std::array<std::uint64_t,2> adma_accepted{},adma_consumed{},adma_queued{},adma_padding{},adma_discarded{};
    bool adma_valid{};
};
using ClockProbe = ClockSnapshot (*)() noexcept;
struct Event {
    ClockSnapshot clock{};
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
bool configure_trace(std::string_view verified_boot_elf_sha256, ClockProbe = nullptr);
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

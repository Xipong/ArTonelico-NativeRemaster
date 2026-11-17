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
// Opt-in, stopped-EE configuration. Header admission must validate the original
// archive/member key and exact original rate/frame count against the catalog.
// A stored original-header hash is optional extra content-drift protection.
// PCM is staged, never guest memory.
enum class ReplacementPhase { Header, Pcm };
struct ReplacementRequest {
    ReplacementPhase phase{};
    std::uint32_t archive{}, member{}, sample_rate{}, total_frames{};
    std::uint64_t frame_offset{};
    std::span<const std::uint8_t> original_header;
    std::span<std::int16_t> left, right;
    std::uint32_t loop_begin{}, loop_end{}; // both zero for finite source
};
// Synchronous single-EE-thread provider; must not reenter/configure/invalidate.
using ReplacementProvider = bool (*)(void *, const ReplacementRequest &);
struct ReplacementStats { std::uint64_t headers{}, blocks{}, frames{}, rejected{}; bool enabled{}; };
bool configure_replacement(std::string_view verified_boot_elf_sha256, ReplacementProvider, void *context=nullptr);
// Required on reset/load, owner teardown, or timeline discontinuity. Keeps provider.
void invalidate_replacement_bindings();
ReplacementStats replacement_stats();
// Separate from passive trace; no CPU/status/clock edits, only validated PCM commits.
void replacement_observe(const Cpu &, std::uint32_t pc);
// Independent read-only diagnostics. All configure/export calls require stopped EE.
// Scalar array offsets are embedded in exported JSON. Physical record order
// is not chronological after sample eviction; JSON export sorts by sequence.
struct LoopCapture {
 std::uint64_t sequence{},generation{},saved_history_hash{},current_history_hash{},header_hash{};
 std::uint32_t header_bytes{},header_version{};
 std::uint32_t mapping_state{},mapping_frame{},mapping_frames{};
 std::uint32_t pc{},reason{},archive{},member{},h{},t{},d{},j{};
 std::array<std::uint32_t,7> h_values{};
 std::array<std::uint32_t,8> t_values{};
 std::array<std::uint32_t,21> d_values{};
 std::array<std::uint32_t,6> j_values{};
};
// Read-only mapper of the exact publication-aligned, block-aligned loop path.
// A candidate alone never authorizes PCM: the separate opt-in consumer must also
// enforce fresh identity, exact source metadata and transactional memory bounds.
enum class LoopMapPhase : std::uint32_t { Empty, Intro, Body, IntroTransition, RepeatTransition, Restored, Rejected };
struct LoopMapping { bool candidate{};std::uint32_t source_frame{},frames{}; };
struct LoopMapper {
 LoopMapPhase phase{};
 std::uint64_t generation{},saved_history{},publication_pairs{},wraps{};
 std::array<std::uint32_t,4> owners{};
 std::uint32_t archive{},member{},total{},start{},end{},start_byte{},end_byte{},baseline{};
 std::uint32_t published{},cursor{},segment{},loop_count{},pending_frames{},pending_bytes{},before_bytes{},before_source_bytes{};
 bool pending{};
 LoopMapping consume(const LoopCapture &);
};
inline bool loop_capture_enabled=false; // stopped-EE configuration only
struct LoopCaptureStats {std::uint64_t observed{},dropped{},evicted{};std::size_t retained{};bool enabled{};};
bool configure_loop_capture(std::string_view verified_boot_elf_sha256,bool enable);
void disable_loop_capture(); // preserves records and loss counters
LoopCaptureStats loop_capture_stats();
std::span<const LoopCapture> loop_capture_events();
// Drops owners, keeps records and adds explicit discontinuity (reason3).
void invalidate_loop_capture_owners();
void loop_capture_observe(const Cpu&,std::uint32_t pc);
void write_loop_capture_json(std::ostream&);
// Exact retail decoder pair; false means untouched generated fallback.
bool decode_adx_pair(Cpu &);
// Independent left/right sample pair; does not change transport ownership.
bool decode_adx_stereo_pair(Cpu &);
// Full mono block only when no original backedge can preempt.
bool decode_adx_mono_block(Cpu &);
// Complete two-channel block under the same original scheduler contract.
bool decode_adx_stereo_block(Cpu &);
}

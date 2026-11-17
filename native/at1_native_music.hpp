#pragma once
#include <array>
#include <cstdint>
#include <iosfwd>
#include <span>
#include <string_view>
#include "ps2/cpu.hpp"
#include "at1_audio_contract.hpp"
#include "at1_audio_trace.hpp"
#include "at1_audio_loop_contract.hpp"

namespace ps2::at1_native_music {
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

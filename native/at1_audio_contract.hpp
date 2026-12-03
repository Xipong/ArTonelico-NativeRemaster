#pragma once
#include <cstdint>
#include <span>
#include <string_view>

namespace ps2 { struct Cpu; }
namespace ps2::at1_native_music {
// Retail profile identity is shared by the adapter and its catalog provider.
inline constexpr std::string_view retail_sha256 = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
// Replacement boundary, independent of Cpu layout, tracing, and ADX decoding.
// Requests are borrowed for the duration of the synchronous callback only.
// A provider fills staged PCM; only the adapter may commit it to guest RAM.
// Rejection keeps the original decoded PCM. It must not launch a second player,
// acquire the game's SIF queues, retain spans, or change guest CPU/clock state.
// Configuration/invalidation require stopped EE; callbacks run on its sole owner.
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
inline ReplacementStats archive_replacement{};
bool configure_replacement(std::string_view verified_boot_elf_sha256, ReplacementProvider, void *context=nullptr);
// Read-only qualification of one explicitly chosen archive-0 cue's original
// decoded PCM. Available without a pack; mutually exclusive with replacement.
// Configure/disable with EE stopped. Aggregates only; no PCM or RAM is exported.
struct OriginalCueWitnessStats {
    std::uint64_t starts{}, headers{}, blocks{}, frames{}, nonzero_frames{}, stops{}, rejected{}, invalidated{};
    std::uint32_t member{};
    std::uint64_t native_adx_blocks{}, native_adx_pairs{};
    bool enabled{}, require_native_adx{};
};
// Published only by the game audio owner on its serialized producer thread.
inline OriginalCueWitnessStats original_cue_witness{};
// Strict mode qualifies the selected cue's original PCM at the game clock.
bool configure_original_cue_witness(std::string_view verified_boot_elf_sha256, std::uint32_t member,
                                    bool require_native_adx=false);
OriginalCueWitnessStats original_cue_witness_stats();
void disable_original_cue_witness();
// Required on reset/load, owner teardown, or timeline discontinuity. Keeps provider.
void invalidate_replacement_bindings();
ReplacementStats replacement_stats();
// Separate from passive trace; no CPU/status/clock edits, only validated PCM commits.
void replacement_observe(const Cpu &, std::uint32_t pc);
}

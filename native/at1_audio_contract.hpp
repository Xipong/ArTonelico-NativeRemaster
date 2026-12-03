#pragma once
#include <cstdint>
#include <string_view>

namespace ps2::at1_native_music {
// Retail profile identity for the source-bound audio owners.
inline constexpr std::string_view retail_sha256 = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
struct ReplacementStats { std::uint64_t headers{}, blocks{}, frames{}, rejected{}; bool enabled{}; };
inline ReplacementStats archive_replacement{};
// Read-only qualification of one explicitly chosen archive-0 cue's original
// decoded PCM. Available without a pack; mutually exclusive with replacement.
// Configure/disable with EE stopped. Aggregates only; no PCM or RAM is exported.
struct OriginalCueWitnessStats {
    std::uint64_t starts{}, headers{}, blocks{}, frames{}, nonzero_frames{}, stops{}, rejected{}, invalidated{};
    std::uint32_t member{};
    std::uint64_t native_adx_blocks{};
    bool enabled{}, require_native_adx{};
};
// Published only by the game audio owner on its serialized producer thread.
inline OriginalCueWitnessStats original_cue_witness{};
// Strict mode qualifies the selected cue's original PCM at the game clock.
bool configure_original_cue_witness(std::string_view verified_boot_elf_sha256, std::uint32_t member,
                                    bool require_native_adx=false);
OriginalCueWitnessStats original_cue_witness_stats();
void disable_original_cue_witness();
}

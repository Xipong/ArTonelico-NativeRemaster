#pragma once
#include "at1_text_overlay.hpp"
#include <algorithm>
#include <string_view>
namespace ps2::at1_text {
inline constexpr std::size_t guest_pool_bytes=4u<<20;
// Append immutable UI bytes to the shared checked guest-heap allocation BEFORE
// first use. offset is opaque; allocation remains owned by the text runtime.
bool reserve_external_text_blob(std::span<const std::uint8_t> bytes,
                                std::uint32_t &offset, std::string &error);
// Original source-bound AOT seam only; may refuse before heap initialization.
bool ensure_external_text_blob(Cpu &cpu, std::uint32_t original_pc, std::string &error);
// 0 until allocated, outside a registered immutable range, or on byte drift.
std::uint32_t external_text_address(std::uint32_t offset, std::size_t bytes);
// Source owner authenticates the catalog/call generation. At exact 13f2e8,
// publish a copied UI message through the existing word planner/derived slot.
// Safe preflight refusal returns false; partial guest allocator failure throws.
enum class CopyOrigin : std::uint8_t {elf_ui,field_pickup,save_status};
inline constexpr std::string_view save_console_wordmark="IM08SP20IM07SP80IM09SP02IM08SP04";
inline constexpr bool save_console_wordmark_source(std::uint32_t source) {
    constexpr std::uint32_t sources[]{0xa40a58,0xa40bb0,0xa40c38,0xa40cc0,0xa41258};
    return std::ranges::binary_search(sources,source);
}
bool present_external_dialogue(Cpu &cpu, std::uint32_t original_source,
    std::span<const std::uint8_t> original, std::span<const std::uint8_t> target,
    std::uint32_t &published, std::string &error, CopyOrigin origin=CopyOrigin::elf_ui);
}

#pragma once
#include "at1_text_overlay.hpp"
namespace ps2::at1_text {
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
enum class CopyOrigin : std::uint8_t {elf_ui,field_pickup};
bool present_external_dialogue(Cpu &cpu, std::uint32_t original_source,
    std::span<const std::uint8_t> original, std::span<const std::uint8_t> target,
    std::uint32_t &published, std::string &error, CopyOrigin origin=CopyOrigin::elf_ui);
}

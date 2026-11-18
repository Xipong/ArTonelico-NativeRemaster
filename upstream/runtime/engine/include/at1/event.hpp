#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace at1::event {

// All references are file offsets. The parser owns no machine or renderer state.
struct Dialogue {
    std::array<std::uint32_t, 5> metadata;
    std::uint32_t text;
};
struct Script {
    std::vector<Dialogue> dialogue;
    std::array<std::uint32_t, 2> streams{};
    std::vector<std::vector<std::uint32_t>> choices;
};

Script parse(std::span<const std::uint8_t> bytes);

inline constexpr std::uint32_t opcode_base = 0x7ffff000;
inline constexpr std::uint32_t stream_end = opcode_base + 0x3f;
inline constexpr std::uint32_t label_opcode = opcode_base + 0x57;
inline constexpr unsigned opcode_width_entries = 0x1c8;
inline constexpr unsigned label_slots = 50;
inline constexpr std::int32_t minimum_label_budget = 363;

struct LabelIndex {
    std::array<std::uint32_t, label_slots> entries;
    std::uint32_t terminator_word;
    std::uint32_t last_opcode_word;
    std::uint32_t instruction_cost;
};

// Bounded little-endian words. Opcode widths are in words and label offsets
// are relative to the program. Refusal leaves both inputs unchanged.
std::optional<LabelIndex> index_labels(std::span<const std::uint8_t> program,
                                       std::span<const std::uint8_t> opcode_widths,
                                       std::uint32_t budget);
} // namespace at1::event

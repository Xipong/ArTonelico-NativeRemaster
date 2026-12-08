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
struct Stream {
    std::uint32_t offset;
    std::uint32_t words;
};
struct Script {
    std::vector<Dialogue> dialogue;
    std::array<Stream, 2> streams{};
    std::vector<std::vector<std::uint32_t>> choices;
};

Script parse(std::span<const std::uint8_t> bytes);

inline constexpr std::uint32_t opcode_base = 0x7ffff000;
inline constexpr std::uint32_t stream_end = opcode_base + 0x3f;
inline constexpr std::uint32_t label_opcode = opcode_base + 0x57;
inline constexpr std::uint32_t first_variable = 0x7ffffff0u;
inline constexpr unsigned variable_slots = 16;
inline constexpr unsigned opcode_width_entries = 0x1c8;
inline constexpr unsigned label_slots = 50;

struct LabelIndex {
    std::array<std::uint32_t, label_slots> entries;
    std::uint32_t words;
    unsigned commands;
    unsigned definitions;
};
struct VariableUse {
    std::uint32_t word;
    std::uint8_t slot;
};
struct VariableBindings {
    std::uint32_t words;
    std::vector<VariableUse> uses;
};
enum class CommandKind : std::uint8_t {
    effect, marker, end, stop, clear_skip, branch, choice, choice_alternate,
    dialogue, dialogue_alternate, wait,
};
struct Command {
    std::uint32_t word;
    std::array<std::uint32_t, 2> operands;
    std::uint16_t opcode;
    std::uint8_t width;
    CommandKind kind;

    bool ends_execution() const { return kind == CommandKind::end || kind == CommandKind::stop; }
    bool stops_skip() const { return ends_execution() || kind == CommandKind::clear_skip; }
};
struct Program {
    LabelIndex labels;
    VariableBindings variables;
    std::vector<Command> instructions;

    std::size_t command_index(std::uint32_t word) const;
};

// The same decoder accepts a file extent or an embedded program bounded by its
// containing memory. It stops at the authored end command in either form.
std::optional<LabelIndex> index_labels(std::span<const std::uint8_t> program,
                                      std::span<const std::uint8_t> opcode_widths);
std::optional<VariableBindings> bind_variables(std::span<const std::uint8_t> program);
std::optional<Program> decode_embedded(std::span<const std::uint8_t> program,
                                       std::span<const std::uint8_t> opcode_widths);
// A live embedded stream has a bound but no known end. Each word must be
// observed where the decoder actually reads it, rather than borrowing RAM
// through the end of the machine. The reader is never invoked past its bound.
struct WordSource {
    std::uint32_t count;
    std::uint32_t base;
    std::uint32_t (*read)(std::uint32_t base, std::uint32_t index);
    std::uint32_t operator()(std::uint32_t index) const { return read(base,index); }
};
std::optional<LabelIndex> index_labels(WordSource program, std::span<const std::uint8_t> opcode_widths);
std::optional<VariableBindings> bind_variables(WordSource program);
std::optional<Program> decode_embedded(WordSource program, std::span<const std::uint8_t> opcode_widths);
Program decode(std::span<const std::uint8_t> program, std::span<const std::uint8_t> opcode_widths);
} // namespace at1::event

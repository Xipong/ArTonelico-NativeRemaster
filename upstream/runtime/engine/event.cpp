#include "at1/event.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace at1::event {
namespace {
std::uint32_t little_endian_word(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
CommandKind command_kind(unsigned opcode) {
    switch (opcode) {
    case 0x03f: return CommandKind::end;
    case 0x048: case 0x057: return CommandKind::marker;
    case 0x058: return CommandKind::stop;
    case 0x05e: return CommandKind::dialogue;
    case 0x060: return CommandKind::dialogue_alternate;
    case 0x0cf: return CommandKind::choice;
    case 0x0d0: return CommandKind::choice_alternate;
    case 0x0d3: return CommandKind::branch;
    case 0x0d8: return CommandKind::clear_skip;
    case 0x0f0: return CommandKind::wait;
    default: return CommandKind::effect;
    }
}
}

Script parse(std::span<const std::uint8_t> bytes) {
    std::size_t cursor = 0;
    auto take = [&](std::size_t count) {
        if (count > bytes.size() - cursor) throw std::runtime_error("truncated EVD");
        const auto offset = cursor;
        cursor += count;
        return offset;
    };
    auto word = [&]() -> std::uint32_t {
        return little_endian_word(bytes.data() + take(4));
    };
    auto text = [&]() -> std::uint32_t {
        const auto length = word();
        // Retail advances to the *next* word, even for an aligned length.
        if (!length || length > bytes.size() - cursor) throw std::runtime_error("invalid EVD text length");
        const auto offset = take((std::size_t(length) / 4 + 1) * 4);
        if (bytes[offset + length - 1] != 0) throw std::runtime_error("unterminated EVD text");
        return static_cast<std::uint32_t>(offset);
    };

    Script script;
    const auto count = word();
    if (count > (bytes.size() - cursor) / 28) throw std::runtime_error("invalid EVD dialogue count");
    script.dialogue.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        Dialogue entry{};
        for (auto &field : entry.metadata) field = word();
        entry.text = text();
        script.dialogue.push_back(entry);
    }
    for (auto &stream : script.streams) {
        const auto words = word();
        if (words > (bytes.size() - cursor) / 4) throw std::runtime_error("truncated EVD command stream");
        stream = {static_cast<std::uint32_t>(take(std::size_t(words) * 4)), words};
    }
    const auto groups = word();
    if (groups > 20) throw std::runtime_error("too many EVD choice groups");
    script.choices.resize(groups);
    for (auto &group : script.choices) {
        const auto options = word();
        if (options >= 10) throw std::runtime_error("too many EVD choices for descriptor");
        group.reserve(options);
        for (std::uint32_t i = 0; i < options; ++i) group.push_back(text());
    }
    if (cursor != bytes.size()) throw std::runtime_error("unexpected EVD trailing bytes");
    return script;
}

namespace {
template<class Word>
std::optional<LabelIndex> scan_labels(std::uint32_t word_count, const Word &word,
                                     std::span<const std::uint8_t> opcode_widths) {
    if (!word_count || opcode_widths.size() != opcode_width_entries * 4)
        return std::nullopt;

    LabelIndex result{};
    result.entries.fill(0xffffffffu);
    for (std::uint32_t index = 0; index < word_count;) {
        const auto code = word(index);
        if (code == stream_end) {
            result.words = static_cast<std::uint32_t>(index + 1);
            return result;
        }
        const auto opcode = code - opcode_base;
        if (opcode >= opcode_width_entries)
            return std::nullopt;
        const auto width = little_endian_word(opcode_widths.data() + opcode * 4);
        if (!width || width >= word_count - index)
            return std::nullopt;

        ++result.commands;
        if (code == label_opcode) {
            if (width < 2) return std::nullopt;
            const auto label = word(index + 1);
            if (label >= result.entries.size())
                return std::nullopt;
            result.entries[label] = static_cast<std::uint32_t>(index);
            ++result.definitions;
        }
        index += width;
    }
    return std::nullopt;
}

template<class Word>
std::optional<VariableBindings> scan_variables(std::uint32_t word_count, const Word &word) {
    VariableBindings result{};
    for (std::uint32_t i = 0; i < word_count; ++i) {
        const auto value = word(i);
        if (value == stream_end) {
            result.words = i + 1;
            return result;
        }
        const auto slot = value - first_variable;
        if (slot < variable_slots)
            result.uses.push_back({i, static_cast<std::uint8_t>(slot)});
    }
    return std::nullopt;
}

template<class Word>
std::optional<Program> decode_words(std::uint32_t count, const Word &word,
                                    std::span<const std::uint8_t> opcode_widths) {
    auto labels = scan_labels(count,word,opcode_widths);
    if (!labels) return std::nullopt;
    auto variables = scan_variables(labels->words,word);
    if (!variables) return std::nullopt;

    Program result{*labels, std::move(*variables), {}};
    result.instructions.reserve(labels->commands + 1);
    for (std::uint32_t at = 0; at < labels->words;) {
        const auto opcode = word(at) - opcode_base;
        const auto width = at + 1 == labels->words ? 1u : little_endian_word(opcode_widths.data() + opcode * 4);
        if (width > std::numeric_limits<std::uint8_t>::max()) return std::nullopt;
        Command command{at, {}, static_cast<std::uint16_t>(opcode), static_cast<std::uint8_t>(width),
                        command_kind(opcode)};
        if (command.kind != CommandKind::effect)
            for (unsigned i = 0; i < command.operands.size() && i + 1 < width; ++i)
                command.operands[i] = word(at + 1 + i);
        result.instructions.push_back(command);
        at += width;
    }
    return result;
}

bool valid_words(std::span<const std::uint8_t> program) {
    return program.size()%4==0 && program.size()/4<=std::numeric_limits<std::uint32_t>::max();
}

auto byte_reader(std::span<const std::uint8_t> program) {
    return [program](std::uint32_t i) {return little_endian_word(program.data()+std::size_t(i)*4);};
}
}

std::size_t Program::command_index(std::uint32_t word) const {
    const auto it = std::lower_bound(instructions.begin(), instructions.end(), word,
                                    [](const Command &cmd, std::uint32_t at) { return cmd.word < at; });
    if (it == instructions.end() || it->word != word)
        throw std::runtime_error("event destination is not a command boundary");
    return static_cast<std::size_t>(it - instructions.begin());
}

std::optional<LabelIndex> index_labels(std::span<const std::uint8_t> program,
                                      std::span<const std::uint8_t> opcode_widths) {
    if(!valid_words(program))return std::nullopt;
    return scan_labels(static_cast<std::uint32_t>(program.size()/4),byte_reader(program),opcode_widths);
}
std::optional<VariableBindings> bind_variables(std::span<const std::uint8_t> program) {
    if(!valid_words(program))return std::nullopt;
    return scan_variables(static_cast<std::uint32_t>(program.size()/4),byte_reader(program));
}
std::optional<Program> decode_embedded(std::span<const std::uint8_t> program,
                                       std::span<const std::uint8_t> opcode_widths) {
    if(!valid_words(program))return std::nullopt;
    return decode_words(static_cast<std::uint32_t>(program.size()/4),byte_reader(program),opcode_widths);
}

std::optional<LabelIndex> index_labels(WordSource program, std::span<const std::uint8_t> opcode_widths) {
    if(!program.read)return std::nullopt;
    return scan_labels(program.count,program,opcode_widths);
}
std::optional<VariableBindings> bind_variables(WordSource program) {
    if(!program.read)return std::nullopt;
    return scan_variables(program.count,program);
}
std::optional<Program> decode_embedded(WordSource program,std::span<const std::uint8_t> opcode_widths) {
    if(!program.read)return std::nullopt;
    return decode_words(program.count,program,opcode_widths);
}

Program decode(std::span<const std::uint8_t> program, std::span<const std::uint8_t> opcode_widths) {
    auto result = decode_embedded(program, opcode_widths);
    if (!result || result->labels.words != program.size() / 4 || result->variables.words != result->labels.words)
        throw std::runtime_error("invalid EVD command stream");
    return std::move(*result);
}
} // namespace at1::event

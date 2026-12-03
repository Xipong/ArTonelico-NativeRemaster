#include "at1/event.hpp"
#include <limits>
#include <stdexcept>
#include <utility>

namespace at1::event {
namespace {
std::uint32_t little_endian_word(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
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

std::optional<LabelIndex> index_labels(std::span<const std::uint8_t> program,
                                      std::span<const std::uint8_t> opcode_widths) {
    const auto word_count = program.size() / 4;
    if (!word_count || program.size() % 4 || word_count > std::numeric_limits<std::uint32_t>::max() ||
        opcode_widths.size() != opcode_width_entries * 4)
        return std::nullopt;

    LabelIndex result{};
    result.entries.fill(0xffffffffu);
    const auto word = [&](std::size_t index) { return little_endian_word(program.data() + index * 4); };
    for (std::size_t index = 0; index < word_count;) {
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

std::optional<VariableBindings> bind_variables(std::span<const std::uint8_t> program) {
    const auto word_count = program.size() / 4;
    if (program.size() % 4 || word_count > std::numeric_limits<std::uint32_t>::max())
        return std::nullopt;

    VariableBindings result{};
    for (std::uint32_t i = 0; i < word_count; ++i) {
        const auto word = little_endian_word(program.data() + std::size_t(i) * 4);
        if (word == stream_end) {
            result.words = i + 1;
            return result;
        }
        const auto slot = word - first_variable;
        if (slot < variable_slots)
            result.uses.push_back({i, static_cast<std::uint8_t>(slot)});
    }
    return std::nullopt;
}

Program decode(std::span<const std::uint8_t> program, std::span<const std::uint8_t> opcode_widths) {
    auto labels = index_labels(program, opcode_widths);
    auto variables = bind_variables(program);
    if (!labels || !variables || labels->words != program.size() / 4 || variables->words != labels->words)
        throw std::runtime_error("invalid EVD command stream");
    return {*labels, std::move(*variables)};
}
} // namespace at1::event

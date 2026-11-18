#include "at1/event.hpp"
#include <limits>
#include <stdexcept>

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
        stream = static_cast<std::uint32_t>(take(std::size_t(words) * 4));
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
                                       std::span<const std::uint8_t> opcode_widths,
                                       std::uint32_t budget) {
    const auto word_count = program.size() / 4;
    if (!word_count || program.size() % 4 || word_count > std::numeric_limits<std::uint32_t>::max() ||
        opcode_widths.size() != opcode_width_entries * 4 || budget < minimum_label_budget)
        return std::nullopt;

    LabelIndex result{};
    result.entries.fill(0xffffffffu);
    const auto word = [&](std::size_t index) { return little_endian_word(program.data() + index * 4); };
    std::uint64_t cost = word(0) == stream_end ? minimum_label_budget : 371;
    for (std::size_t index = 0; index < word_count;) {
        const auto code = word(index);
        if (code == stream_end) {
            result.terminator_word = static_cast<std::uint32_t>(index);
            result.instruction_cost = static_cast<std::uint32_t>(cost);
            return result;
        }
        const auto opcode = code - opcode_base;
        if (opcode >= opcode_width_entries)
            return std::nullopt;
        const auto width = little_endian_word(opcode_widths.data() + opcode * 4);
        if (!width || width >= word_count - index)
            return std::nullopt;

        result.last_opcode_word = static_cast<std::uint32_t>(index);
        cost += 16;
        if (code == label_opcode) {
            const auto label = word(index + 1);
            if (label >= result.entries.size())
                return std::nullopt;
            result.entries[label] = static_cast<std::uint32_t>(index);
            cost += 5;
        }
        if (cost > budget)
            return std::nullopt;
        index += width;
    }
    return std::nullopt;
}
} // namespace at1::event

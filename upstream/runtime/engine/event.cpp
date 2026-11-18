#include "at1/event.hpp"
#include <stdexcept>

namespace at1::event {
Script parse(std::span<const std::uint8_t> bytes) {
    std::size_t cursor = 0;
    auto take = [&](std::size_t count) {
        if (count > bytes.size() - cursor) throw std::runtime_error("truncated EVD");
        const auto offset = cursor;
        cursor += count;
        return offset;
    };
    auto word = [&]() -> std::uint32_t {
        const auto *p = bytes.data() + take(4);
        return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
               (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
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
} // namespace at1::event

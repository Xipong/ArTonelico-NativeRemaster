#pragma once

#include "at1_utf8.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace at1::named_text {
inline constexpr std::size_t max_bytes = 256;
inline constexpr std::size_t max_pattern_scalars = 96;
inline constexpr std::size_t max_render_scalars = 512;
inline constexpr std::size_t max_fields = 16;

inline bool display_scalar(char32_t scalar) {
    return scalar >= U' ' && scalar <= 0x10ffff &&
           !(scalar >= 0x7f && scalar <= 0x9f) &&
           !(scalar >= 0xd800 && scalar <= 0xdfff) &&
           scalar != 0x2028 && scalar != 0x2029;
}

struct Part {
    char32_t literal{};
    // A slot in the caller's schema. The sentinel identifies a literal.
    std::size_t field = max_fields;
};
struct Program {
    std::array<Part, max_pattern_scalars> parts{};
    std::size_t size{};
    std::size_t fields{};
};

// Compile once when the user catalog is admitted. Supplied values are plain
// text, so braces or '%' inside a value never introduce further instructions.
inline std::optional<Program> compile(std::string_view bytes,
                                      std::span<const std::string_view> required = {}) {
    if (bytes.size() > max_bytes || required.size() > max_fields) return {};
    std::u32string decoded;
    if (utf8::decode(bytes, max_pattern_scalars, decoded) != utf8::Error::none ||
        !std::all_of(decoded.begin(), decoded.end(), display_scalar)) return {};
    const std::u32string_view text(decoded);
    Program result;
    result.fields = required.size();
    unsigned seen = 0;
    for (std::size_t pos = 0; pos < text.size();) {
        const auto scalar = text[pos++];
        if (scalar != U'{' && scalar != U'}') {
            result.parts[result.size++].literal = scalar;
            continue;
        }
        if (pos < text.size() && text[pos] == scalar) {
            ++pos;
            result.parts[result.size++].literal = scalar;
            continue;
        }
        if (scalar == U'}') return {};
        const auto close = text.find(U'}', pos);
        if (close == text.npos || close == pos) return {};
        const auto name = text.substr(pos, close - pos);
        const auto found = std::find_if(required.begin(), required.end(), [&](std::string_view field) {
            return std::equal(name.begin(), name.end(), field.begin(), field.end());
        });
        if (found == required.end()) return {};
        const auto field = std::size_t(found - required.begin());
        const unsigned bit = 1u << field;
        if (seen & bit) return {};
        seen |= bit;
        result.parts[result.size++].field = field;
        pos = close + 1;
    }
    if (seen != (1u << required.size()) - 1) return {};
    return result;
}

inline std::optional<std::u32string> render(const Program &program,
                                            std::span<const std::u32string_view> values,
                                            std::size_t scalar_limit = max_pattern_scalars) {
    if (values.size() != program.fields || program.fields > max_fields ||
        program.size > program.parts.size()) return {};
    const auto limit = std::min(scalar_limit, max_render_scalars);
    std::u32string text;
    for (auto part : std::span(program.parts).first(program.size)) {
        if (part.field == max_fields) {
            if (text.size() == limit || !display_scalar(part.literal)) return {};
            text.push_back(part.literal);
            continue;
        }
        if (part.field >= values.size()) return {};
        const auto value = values[part.field];
        if (value.size() > limit - text.size() ||
            !std::all_of(value.begin(), value.end(), display_scalar)) return {};
        text.append(value);
    }
    return text;
}
}

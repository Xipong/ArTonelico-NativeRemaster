#pragma once
// Measured native text flow. No CPU, guest addresses, font service or renderer.
// The source adapter owns decoding and supplies exact, contiguous token spans;
// this planner owns CR insertion and the bounded native line/glyph arrays.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace at1::text_flow {
struct Token {
    std::uint32_t offset{}, size{}, advance{}, ink{}, columns{}, operations{};
    bool metric{}, break_after{}, newline{};
};
struct Layout {
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint32_t> offsets, advances;
    unsigned lines = 1;
};
enum class Error { none, input, width, lines, glyphs, bytes };
inline const char *message(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::input: return "invalid measured text/token span";
    case Error::width: return "unbreakable word exceeds native pixel width/254-pair line";
    case Error::lines: return "proportional native 20-line capacity";
    case Error::glyphs: return "proportional native 255-glyph capacity";
    case Error::bytes: return "derived layout exceeds 4096 bytes including inserted CR";
    }
    return "invalid measured text error";
}
// A failed plan leaves out unchanged. Every source byte (including controls and
// the final NUL) is retained, with only whole CR tokens inserted between words.
// Metrics index the resulting immutable byte stream, not the input token list.
inline Error plan(std::span<const std::uint8_t> source, std::span<const Token> tokens,
                  std::uint32_t width, Layout &out) {
    if (!width || width > 65535 || source.empty() || source.size() > 4096 ||
        source.back() || std::find(source.begin(), source.end()-1, 0) != source.end()-1)
        return Error::input;
    std::size_t consumed = 0;
    for (const auto &t : tokens) {
        if (!t.size || t.offset != consumed || t.size > source.size()-1-consumed)
            return Error::input;
        if (t.newline && (t.size != 2 || source[t.offset] != 'C' || source[t.offset+1] != 'R' ||
                         t.advance || t.ink || t.columns || t.operations || t.metric || t.break_after))
            return Error::input;
        consumed += t.size;
    }
    if (consumed != source.size()-1) return Error::input;
    Layout next;
    std::uint64_t x = 0, columns = 0, total = 0;
    auto newline = [&]() {
        if (next.lines >= 20) return Error::lines;
        if (next.bytes.size() > 4093) return Error::bytes;
        next.bytes.insert(next.bytes.end(), {'C', 'R'});
        ++next.lines; x = 0; columns = 0;
        return Error::none;
    };
    auto flush = [&](std::size_t first, std::size_t last) {
        std::uint64_t pen = 0, right = 0, count = 0;
        for (std::size_t i = first; i < last; ++i) {
            const auto &t = tokens[i];
            right = std::max(right, pen+t.ink); pen += t.advance; count += t.columns;
        }
        if (std::max(pen, right) > width || count > 254) return Error::width;
        if ((columns || x) && (std::max(x+pen, x+right) > width || columns+count > 254)) {
            const auto error = newline(); if (error != Error::none) return error;
        }
        for (std::size_t i = first; i < last; ++i) {
            const auto &t = tokens[i];
            if (total+t.operations > 255) return Error::glyphs;
            if (t.size > 4095-next.bytes.size()) return Error::bytes;
            if (t.metric) {
                next.offsets.push_back(std::uint32_t(next.bytes.size()));
                next.advances.push_back(t.advance);
            }
            total += t.operations; columns += t.columns; x += t.advance;
            next.bytes.insert(next.bytes.end(), source.begin()+t.offset, source.begin()+t.offset+t.size);
        }
        return Error::none;
    };
    std::size_t first = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].newline) {
            auto error = flush(first, i); if (error != Error::none) return error;
            error = newline(); if (error != Error::none) return error;
            first = i+1;
        } else if (tokens[i].break_after) {
            const auto error = flush(first, i+1); if (error != Error::none) return error;
            first = i+1;
        }
    }
    const auto error = flush(first, tokens.size()); if (error != Error::none) return error;
    next.bytes.push_back(0);
    out = std::move(next);
    return Error::none;
}
}

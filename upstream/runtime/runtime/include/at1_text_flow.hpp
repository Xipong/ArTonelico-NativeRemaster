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
    // Blank ink may lose its advance only at an automatic right-edge wrap;
    // its bytes, glyph operation and metric slot are still retained.
    bool space{}, glue_left{}, glue_right{};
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
    case Error::width: return "unbreakable token group exceeds native pixel width/254-pair line";
    case Error::lines: return "proportional native 20-line capacity";
    case Error::glyphs: return "proportional native 255-glyph capacity";
    case Error::bytes: return "derived layout exceeds 4096 bytes including inserted CR";
    }
    return "invalid measured text error";
}
// A failed plan leaves out unchanged. Every source byte (including controls and
// the final NUL) is retained, with only whole CR tokens inserted at legal token boundaries.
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
                         t.advance || t.ink || t.columns || t.operations || t.metric || t.break_after ||
                         t.space || t.glue_left || t.glue_right))
            return Error::input;
        consumed += t.size;
    }
    if (consumed != source.size()-1) return Error::input;
    // Word separators and emergency splits must share the same glue rules.
    // Ordinary blanks and zero-width controls do not become punctuation's
    // owner: protect every boundary up to the next nonblank visible token.
    // Authored CR remains an explicit break, even beside glued punctuation.
    std::vector<bool> breakable(tokens.size()+1,true);
    std::size_t previous=tokens.size();
    for(std::size_t i=0;i<tokens.size();++i) {
        const auto &t=tokens[i];
        if(t.newline){previous=tokens.size();continue;}
        if(t.space || !(t.metric || t.advance || t.ink || t.columns))continue;
        if(previous!=tokens.size() && (tokens[previous].glue_right || t.glue_left))
            std::fill(breakable.begin()+previous+1,breakable.begin()+i+1,false);
        previous=i;
    }
    Layout next;
    std::uint64_t x = 0, columns = 0, total = 0;
    auto newline = [&]() {
        if (next.lines >= 20) return Error::lines;
        if (next.bytes.size() > 4093) return Error::bytes;
        next.bytes.insert(next.bytes.end(), {'C', 'R'});
        ++next.lines; x = 0; columns = 0;
        return Error::none;
    };
    struct Extent { std::uint64_t pen{}, right{}, columns{}; bool trim{}; };
    auto fits = [&](const Extent &e, std::uint64_t origin, std::uint64_t count) {
        return origin+std::max(e.pen,e.right) <= width && count+e.columns <= 254;
    };
    auto measure = [&](std::size_t first, std::size_t last, std::uint64_t origin) {
        Extent e;
        for (std::size_t i=first;i<last;++i) {
            const auto &t=tokens[i];
            e.right=std::max(e.right,e.pen+t.ink);
            // A blank at the right edge must not force an otherwise fitting
            // word onto another row or become a row of its own. Never drop ink.
            e.trim=i+1==last && t.space && !t.ink && origin+e.pen<=width && origin+e.pen+t.advance>width;
            e.pen+=e.trim?0:t.advance;e.columns+=t.columns;
        }
        return e;
    };
    auto append = [&](std::size_t first, std::size_t last, bool trim) {
        for (std::size_t i = first; i < last; ++i) {
            const auto &t = tokens[i];
            if (total+t.operations > 255) return Error::glyphs;
            if (t.size > 4095-next.bytes.size()) return Error::bytes;
            const auto advance=trim && i+1==last ? 0u : t.advance;
            if (t.metric) {
                next.offsets.push_back(std::uint32_t(next.bytes.size()));
                next.advances.push_back(advance);
            }
            total += t.operations; columns += t.columns; x += advance;
            next.bytes.insert(next.bytes.end(), source.begin()+t.offset, source.begin()+t.offset+t.size);
        }
        return Error::none;
    };
    auto flush = [&](std::size_t first, std::size_t last) {
        auto extent=measure(first,last,x);
        if (fits(extent,x,columns)) return append(first,last,extent.trim);
        if (x || columns) { const auto error=newline();if(error!=Error::none)return error; }
        extent=measure(first,last,0);
        if (fits(extent,0,0)) return append(first,last,extent.trim);
        // A long translated word or unspaced Japanese run can use several
        // lines. Split only between complete visible tokens, keeping opening
        // and closing punctuation and compound controls on their owning side.
        while (first<last) {
            Extent part;std::size_t cut=first;const Token *previous=nullptr;
            bool split=false;
            for (std::size_t i=first;i<last;++i) {
                const auto &t=tokens[i];
                const bool visible=t.metric || t.advance || t.ink || t.columns;
                if (visible && previous && breakable[i] && !previous->glue_right && !t.glue_left) cut=i;
                part.right=std::max(part.right,part.pen+t.ink);
                part.trim=i+1==last && t.space && !t.ink && part.pen<=width && part.pen+t.advance>width;
                part.pen+=part.trim?0:t.advance;part.columns+=t.columns;
                if (!fits(part,0,0)) {
                    if (cut==first) return Error::width;
                    auto error=append(first,cut,false);if(error!=Error::none)return error;
                    error=newline();if(error!=Error::none)return error;
                    first=cut;split=true;break;
                }
                if (visible) previous=&t;
            }
            if (!split) return append(first,last,part.trim);
        }
        return Error::none;
    };
    std::size_t first = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].newline) {
            auto error = flush(first, i); if (error != Error::none) return error;
            error = newline(); if (error != Error::none) return error;
            first = i+1;
        } else if (tokens[i].break_after && breakable[i+1]) {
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

#include "at1_story_controls.hpp"
#include "ps2/fpu.hpp"
#include <algorithm>
#include <cstring>
#include <string_view>

namespace ps2::at1_story_controls {
Token parse(std::span<const std::uint8_t> b, std::size_t at, unsigned version) noexcept {
    if (version < 1 || version > kFieldPickupGrammar || at >= b.size()) return {};
    const auto matches = [&](std::string_view s) {
        return s.size() <= b.size() - at &&
            std::memcmp(b.data() + at, s.data(), s.size()) == 0;
    };
    if (matches("CR")) return {Kind::newline, 2};
    if (version==kFieldPickupGrammar) {
        // 58dfc8 indexed by the original IM decoder. Each retail item badge
        // descriptor is 22x22, neither a text glyph nor a synthesized icon.
        constexpr std::string_view names[]={"IM1A","IM1B","IM1C","IM1D","IM1E","IM1F","IM20","IM21"};
        constexpr std::uint32_t descriptors[]={0x412c24,0x412c38,0x412c4c,0x412c60,
                                              0x412cc4,0x412cd8,0x412cec,0x412d00};
        for (unsigned i=0;i<std::size(names);++i)
            if (matches(names[i])) return {Kind::image,4,std::uint16_t(0x1a+i),352,352,0,descriptors[i]};
        return {};
    }
    for (const auto color : {"CLBK", "CLRE", "CLGR", "CLBL", "CLNR", "CLR1", "CLG1", "CLP1"})
        if (matches(color)) return {Kind::color, 4};
    if (version < 3) return {};
    // Table 0x58dfc8, signed16+10/+12 << 4. UI retains its own allowlist.
    if (matches("IM00")) return {Kind::image, 4, 0, 320, 352, 0, 0x413430};
    if (matches("IM03")) return {Kind::image, 4, 3, 320, 352, 0, 0x4134a8};
    if (version == 4) {
        if (matches("IM04")) return {Kind::image, 4, 4, 320, 352, 0, 0x4134d0};
        if (matches("IM07")) return {Kind::image, 4, 7, 1936, 352, 0, 0x4144b0};
        if (matches("IM08")) return {Kind::image, 4, 8, 176, 352, 0, 0x4144c4};
        if (matches("IM09")) return {Kind::image, 4, 9, 176, 352, 0, 0x4144d8};
        const auto hex = [](std::uint8_t c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        if (matches("SP") && b.size()-at >= 4) {
            const auto hi=hex(b[at+2]),lo=hex(b[at+3]);
            if (hi>=0 && lo>=0) return {Kind::spacing,4,std::uint16_t(hi*16+lo)};
        }
        return {};
    }
    // Green Song Magic controls, Event/98.evd:dialogue/4 and /9.
    if (matches("IM02")) return {Kind::image, 4, 0x02, 320, 352, 0, 0x413480};
    if (matches("IM22")) return {Kind::image, 4, 0x22, 320, 352, 0, 0x413548};
    if (matches("IM23")) return {Kind::image, 4, 0x23, 320, 352, 0, 0x413570};
    if (matches("VB15")) return {Kind::vibration, 4, 0x15};
    if (matches("CS30")) return {Kind::legacy_ascii, 4, 0, 0, 0, 2};
    if (matches("SC15")) return {Kind::scale, 4, 0x15 * 100 / 32}; // Event/303, three lines
    if (matches("SC25")) return {Kind::scale, 4, 0x25 * 100 / 32};
    if (matches("SC30")) return {Kind::scale, 4, 0x30 * 100 / 32};
    if (matches("SC50")) return {Kind::scale, 4, 0x50 * 100 / 32};
    if (matches("1X")) return {Kind::scale, 2, 100};
    return {};
}

namespace {
// Retail 2f0a3fe2. 1338a8/1338d4 set the charset and glyph descriptor;
// 11a374 reads signed16(record+6) - signed16(record+2) + 1 (20-byte stride).
constexpr std::string_view alphabet0 = "0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"; // 40bef8
constexpr std::uint8_t widths0[] = { // 40e678
    14,14,14,14,13,14,15,16,15,16,14,15,18,22,24,15,21,29,17,20,25,20,10,14,15,19,14,17,17,16,16,15,
    17,19,19,21,19,15,18,22,24,15,21,29,17,20,25,20,10,14,15,19,14,17,17,16,16,15,17,19,19,21,19,
};
constexpr std::string_view alphabet1 = "0123456789'\"+-=,. /;:!?%&()<>#@*_ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz$~"; // 40be88
constexpr std::uint8_t widths1[] = { // 40eb78
    15,13,15,13,15,14,14,14,14,15,22,22,12,10,12,4,5,11,11,5,4,7,16,21,18,8,8,10,10,18,21,11,
    12,17,15,17,16,15,14,17,17,6,13,17,14,19,17,17,16,18,16,14,15,15,16,21,15,14,14,13,13,12,13,12,
    8,13,13,6,7,13,6,20,14,14,13,14,8,12,8,13,12,17,12,11,11,1,100,
};
static_assert(alphabet0.size() == std::size(widths0) && alphabet1.size() == std::size(widths1));

unsigned alternate_glyph_width(AlternateFontKind kind, std::uint8_t byte) noexcept {
    const auto alphabet = kind == AlternateFontKind::font0 ? alphabet0 : alphabet1;
    const auto pos = alphabet.find(static_cast<char>(byte));
    if (pos == alphabet.npos) return 0;
    return kind == AlternateFontKind::font0 ? widths0[pos] : widths1[pos];
}
}

AlternateFontToken parse_alternate_font(std::span<const std::uint8_t> bytes,
                                        std::size_t offset) noexcept {
    if (offset >= bytes.size() || bytes.size() - offset < 2 || bytes[offset] != '#') return {};
    const auto b = bytes.subspan(offset);
    if (b[1] == '#') return {AlternateFontKind::separator, b.first(2)};
    if (b[1] != '0' && b[1] != '1') return {};
    const auto kind = b[1] == '0' ? AlternateFontKind::font0 : AlternateFontKind::font1;
    for (std::size_t n = 2; n < b.size(); ++n) {
        const auto ch = b[n];
        if (ch == 0 || ch >= 0x80 || ch == '#') return {kind, b.first(n)};
        if (n - 2 >= 255 || !alternate_glyph_width(kind, ch)) return {};
    }
    return {}; // no proven boundary: could consume a following control
}

bool preserves_alternate_font(AlternateFontToken source, AlternateFontToken target) noexcept {
    return source && target && source.kind == target.kind && std::ranges::equal(source.raw, target.raw);
}

std::optional<AlternateFontMetrics> measure_alternate_font(AlternateFontToken token,
                                                          std::uint16_t global_scale_x,
                                                          std::uint16_t d) noexcept {
    if (!token || !d || token.raw.size() < 2 || token.raw.size() > 257) return std::nullopt;
    if (token.kind == AlternateFontKind::separator) return AlternateFontMetrics{};
    // 133900/13398c use the exact EE constants (0xa77098/0xa7709c).
    // 11a374 truncates the signed pixel accumulator *after each glyph*;
    // ordinary float multiplication or a single truncation changes retail widths.
    std::uint32_t fcr{}, pixels{};
    const auto scale = fp::ee::mul(fcr, fp::ee::mul(fcr, fp::cvt_s_w(global_scale_x), 0x3c23d70au), 0x3f400000u);
    for (auto ch : token.raw.subspan(2)) {
        const auto width = alternate_glyph_width(token.kind, ch);
        if (!width) return std::nullopt;
        const auto glyph = fp::ee::mul(fcr, fp::cvt_s_w(width), scale);
        pixels = fp::cvt_w_s(fp::ee::add(fcr, fp::cvt_s_w(pixels), glyph));
        if (pixels > 32767u) return std::nullopt;
    }
    const auto fixed = pixels << 4;
    return AlternateFontMetrics{fixed, fixed / d};
}
}

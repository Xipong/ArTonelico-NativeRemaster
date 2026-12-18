#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

// Closed, source-bound story grammar. This is a token decoder, NOT another
// renderer, font backend or guest-memory writer. Admission must still compare
// source control bytes/order and check native glyph/line/extent capacities.
namespace ps2::at1_story_controls {
enum class Kind : std::uint8_t {
    unsupported, newline, color, image, vibration, legacy_ascii, scale, spacing
};
struct Token {
    Kind kind{Kind::unsupported};
    std::uint8_t consumed{};
    std::uint16_t parameter{};     // image ID; VB/SP value (hex); scale percent
    std::uint16_t width_fixed{};   // unscaled native 1/16-pixel units, image only
    std::uint16_t height_fixed{};
    std::uint8_t ordinary_pairs{}; // CS30 only: two original fallback slots
    std::uint32_t descriptor{};    // image: exact source-bound native descriptor
    explicit operator bool() const noexcept { return consumed != 0; }
};
// Dialogue, interface elements and field pickup labels use distinct control sets.
enum class Grammar : std::uint8_t { dialogue, interface_text, field_pickup };
// Position and color controls understood by the glyph journal. The actual
// control handlers still author each pen position and local scale.
constexpr Token ink_control(std::string_view tail,Grammar grammar) noexcept {
    if (tail.starts_with("CR"))return {Kind::newline,2};
    if (grammar==Grammar::field_pickup)return {};
    for (const auto color : {"CLBK", "CLRE", "CLGR", "CLBL", "CLNR", "CLR1", "CLG1", "CLP1"})
        if (tail.starts_with(color))return {Kind::color,4};
    if (grammar==Grammar::interface_text) {
        if (!tail.starts_with("SP") || tail.size()<4)return {};
        const auto hex=[](char c) {
            if (c>='0' && c<='9')return c-'0';
            if (c>='A' && c<='F')return c-'A'+10;
            return -1;
        };
        const int hi=hex(tail[2]),lo=hex(tail[3]);
        if (hi>=0 && lo>=0)return {Kind::spacing,4,std::uint16_t(hi*16+lo)};
        return {};
    }
    if (tail.starts_with("1X"))return {Kind::scale,2,100};
    if (tail.starts_with("SC15"))return {Kind::scale,4,0x15*100/32};
    if (tail.starts_with("SC25"))return {Kind::scale,4,0x25*100/32};
    if (tail.starts_with("SC30"))return {Kind::scale,4,0x30*100/32};
    if (tail.starts_with("SC50"))return {Kind::scale,4,0x50*100/32};
    return {};
}

// offset is a token boundary, span may include a final NUL; never reads past it.
Token parse(std::span<const std::uint8_t> bytes, std::size_t offset = 0,
            Grammar grammar = Grammar::dialogue) noexcept;

enum class AlternateFontKind : std::uint8_t { unsupported, font0, font1, separator };
struct AlternateFontToken {
    AlternateFontKind kind{};
    std::span<const std::uint8_t> raw{}; // exact prefix + payload; size is the native consumed count
    explicit operator bool() const noexcept { return kind != AlternateFontKind::unsupported; }
};
struct AlternateFontMetrics {
    std::uint32_t advance_fixed{}; // 1/16 pixel
    std::uint32_t columns{};       // floor(advance_fixed / D); no immediate wrap
};

// Separate opt-in for authenticated, direct text, not a widening of parse().
// Pass the whole bounded string at the current token boundary, not an isolated
// ASCII run: #0/#1 must see NUL, '#' or a high-bit byte inside the span. '##'
// consumes exactly two bytes; a single '#' is never admitted. Payload is at
// most 255 bytes (the original consumer zero-fills a 256-byte buffer).
AlternateFontToken parse_alternate_font(std::span<const std::uint8_t> bytes,
                                        std::size_t offset = 0) noexcept;
// Authenticate the original resource first, then compare these tokens in
// their original order among all other controls. This comparison does not
// authorize new alternate-font commands or check resource/row identity.
bool preserves_alternate_font(AlternateFontToken source, AlternateFontToken target) noexcept;
// Use object+174 (global X scale), NOT context+60 (local SC/1X scale).
// 133a54..133a88 changes advance and columns, not ordinary count or height.
// Refuse D=0 or signed16 pixel overflow in the underlying 11a248 loop.
std::optional<AlternateFontMetrics> measure_alternate_font(AlternateFontToken token,
                                                          std::uint16_t global_scale_x,
                                                          std::uint16_t d) noexcept;

// Integration contract (retail 2f0a3fe2):
// * IM: preserve original sprite handler 133304..1334e4/114ccc. Add
//   floor(width_fixed*localScaleX/100/D) to columns, NOT ordinary total.
//   Native IM has no immediate wrap. Account width, height, gap in the planner.
// * VB15: handler 13353c sets T+38=1,T+39=0x15,T+40=5 only if T+38==0;
//   persistent animation, no geometric advance. Do not reimplement the effect.
// * CS30: NOT a scale command. Classifier 132fec returns -1/consumed2 for CS
//   and 30; measurement/draw use TWO fixed ordinary slots, no owned-glyph
//   metric override. Preserve the original fallback glyph/cache behavior.
//   The signed-lead typewriter counter 1326a0 does not count these ASCII slots;
//   conservatively include both in the 255 ordinary-operation capacity guard.
// * SC: class 14/4 → 1334e8, base16 suffix via 130b94, integer (value*100)/32.
//   SC and 1X (133524) write context+60/+62 at 133530. No advance or ordinary
//   count; CR does not reset it. Keep the original handler. The two local
//   scales are distinct from the text object's global +174/+176 scales.
}

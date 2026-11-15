#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

// Closed, source-bound opening grammar. This is a token decoder, NOT another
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
// V1/V2 admit only existing CR/colors. V3 additionally admits exactly IM00,
// IM03, VB15, CS30 and 1X; no F/#/SC, arbitrary ASCII, other image IDs or scales.
// Internal version 4 is ONLY the checked ELF-UI copy bridge, not an AT1RU wire
// version: CR/colors, IM00/03/04/07/08/09 and SPxx (uppercase hexadecimal).
// SP advances X in native fixed units, without ordinary/column/scale changes.
// offset is a token boundary, span may include a final NUL; never reads past it.
Token parse(std::span<const std::uint8_t> bytes, std::size_t offset = 0,
            unsigned version = 2) noexcept;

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
// * 1X: handler 133524/133530 sets context+60/+62=100; no CR or advance.
//   Do not treat every consumed2 token as a line break. Local scale is separate
//   from the text object's global +174/+176 scales.
}

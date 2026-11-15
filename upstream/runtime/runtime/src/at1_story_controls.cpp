#include "at1_story_controls.hpp"
#include <cstring>
#include <string_view>

namespace ps2::at1_story_controls {
Token parse(std::span<const std::uint8_t> b, std::size_t at, unsigned version) noexcept {
    if (version < 1 || version > 4 || at >= b.size()) return {};
    const auto matches = [&](std::string_view s) {
        return s.size() <= b.size() - at &&
            std::memcmp(b.data() + at, s.data(), s.size()) == 0;
    };
    if (matches("CR")) return {Kind::newline, 2};
    for (const auto color : {"CLBK", "CLRE", "CLGR", "CLBL", "CLNR", "CLR1", "CLG1", "CLP1"})
        if (matches(color)) return {Kind::color, 4};
    if (version < 3) return {};
    // 58dfc8 descriptor pointers 413430 / 4134a8, signed16+10/+12 << 4.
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
    if (matches("VB15")) return {Kind::vibration, 4, 0x15};
    if (matches("CS30")) return {Kind::legacy_ascii, 4, 0, 0, 0, 2};
    if (matches("1X")) return {Kind::scale, 2, 100};
    return {};
}
}

#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>

namespace ps2 {

struct Press {
    std::uint64_t frame;
    std::uint32_t frames;
    std::uint16_t buttons;
    std::uint8_t stick = 0;
};

struct AxisPress {
    std::uint64_t frame;
    std::uint32_t frames;
    int axis;
    std::uint8_t value;
};

namespace scripted_input {

inline bool number(std::string_view text, auto &value, int base = 10) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value, base);
    return result.ec == std::errc{} && result.ptr == end;
}

inline std::string_view take_field(std::string_view &spec) {
    const auto colon = spec.find(':');
    if (colon == spec.npos) return {};
    const auto field = spec.substr(0, colon);
    spec.remove_prefix(colon + 1);
    return field;
}

inline bool duration(std::string_view &spec, auto &hold) {
    hold.frames = 6;
    const auto colon = spec.find(':');
    if (colon != spec.npos) {
        if (!number(spec.substr(colon + 1), hold.frames) || !hold.frames) return false;
        spec = spec.substr(0, colon);
    }
    return hold.frame <= UINT64_MAX - hold.frames;
}

}

inline bool parse_press(std::string_view spec, Press &press) {
    using namespace std::literals;
    static constexpr std::array names{"select"sv, "l3"sv, "r3"sv, "start"sv, "up"sv, "right"sv, "down"sv,
        "left"sv, "l2"sv, "r2"sv, "l1"sv, "r1"sv, "triangle"sv, "circle"sv, "cross"sv, "square"sv,
        "lup"sv, "ldown"sv, "lleft"sv, "lright"sv};
    Press parsed{};
    if (!scripted_input::number(scripted_input::take_field(spec), parsed.frame) ||
        !scripted_input::duration(spec, parsed)) return false;
    for (;;) {
        const auto plus = spec.find('+');
        const auto name = std::find(names.begin(), names.end(), spec.substr(0, plus));
        if (name == names.end()) return false;
        const auto index = name - names.begin();
        if (index < 16) parsed.buttons |= static_cast<std::uint16_t>(1u << index);
        else parsed.stick |= static_cast<std::uint8_t>(1u << (index - 16));
        if (plus == spec.npos) break;
        spec.remove_prefix(plus + 1);
    }
    press = parsed;
    return true;
}

inline bool parse_axis(std::string_view spec, AxisPress &press) {
    using namespace std::literals;
    static constexpr std::array names{"rx"sv, "ry"sv, "lx"sv, "ly"sv};
    AxisPress parsed{};
    if (!scripted_input::number(scripted_input::take_field(spec), parsed.frame)) return false;
    const auto axis = scripted_input::take_field(spec);
    const auto name = std::find(names.begin(), names.end(), axis);
    if (name == names.end() || !scripted_input::duration(spec, parsed)) return false;
    parsed.axis = static_cast<int>(name - names.begin());
    int base = spec.starts_with('0') ? 8 : 10;
    if (spec.starts_with("0x") || spec.starts_with("0X")) {
        base = 16;
        spec.remove_prefix(2);
    }
    if (!scripted_input::number(spec, parsed.value, base)) return false;
    press = parsed;
    return true;
}

}

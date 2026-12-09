#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace ps2 {

inline std::uint32_t crc32(std::span<const std::uint8_t> bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> entries{};
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            auto value = i;
            for (int bit = 0; bit < 8; ++bit)
                value = (value >> 1) ^ ((value & 1u) ? 0xedb88320u : 0u);
            entries[i] = value;
        }
        return entries;
    }();
    std::uint32_t value = 0xffffffffu;
    for (auto byte : bytes)
        value = (value >> 8) ^ table[(value ^ byte) & 0xffu];
    return ~value;
}

}

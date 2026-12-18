#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>

namespace ps2::iop::at1_ezmidi::bank_detail {

// Both instrument headers and sequences store bounded IECS chunks and
// directories whose final index is inclusive.
inline constexpr std::uint32_t absent = 0xffffffffu;

inline void require(bool accepted, const char *reason) {
    if (!accepted) throw std::runtime_error(reason);
}

class Bytes {
    std::span<const std::uint8_t> bytes_;

public:
    explicit Bytes(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::size_t size() const { return bytes_.size(); }

    Bytes range(std::size_t offset, std::size_t size) const {
        require(offset <= bytes_.size() && size <= bytes_.size() - offset,
                "Truncated EzMIDI bank");
        return Bytes(bytes_.subspan(offset, size));
    }

    std::uint8_t u8(std::size_t offset) const {
        return range(offset, 1).bytes_[0];
    }

    std::int8_t s8(std::size_t offset) const { return std::bit_cast<std::int8_t>(u8(offset)); }

    Bytes tail(std::size_t offset) const {
        return range(offset, size() - offset);
    }

    std::uint16_t u16(std::size_t offset) const {
        const auto row = range(offset, 2).bytes_;
        return std::uint16_t(row[0] | (unsigned(row[1]) << 8));
    }

    std::uint32_t u32(std::size_t offset) const {
        const auto row = range(offset, 4).bytes_;
        return row[0] | (std::uint32_t(row[1]) << 8) | (std::uint32_t(row[2]) << 16) |
               (std::uint32_t(row[3]) << 24);
    }

    Bytes chunk(std::size_t offset, std::string_view kind) const {
        const auto head = range(offset, 12).bytes_;
        const auto signature = std::string_view(reinterpret_cast<const char *>(head.data()), 8);
        require(signature.starts_with("IECS") && signature.substr(4) == kind,
                "Invalid EzMIDI bank chunk");
        const auto length = u32(offset + 8);
        require(length >= 12, "Invalid EzMIDI bank chunk length");
        return range(offset, length);
    }
};

inline std::size_t table_count(Bytes bytes, std::size_t start, std::uint32_t last) {
    const auto count = std::uint64_t(last) + 1;
    require(start <= bytes.size() && count <= (bytes.size() - start) / 4,
            "Invalid EzMIDI bank index");
    return static_cast<std::size_t>(count);
}

}

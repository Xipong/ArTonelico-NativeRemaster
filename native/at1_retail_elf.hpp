#pragma once

#include "at1_sha256.hpp"

namespace ps2 {

// Borrow the authenticated source for disc reads and content bindings. Only
// initialized() goes to the prelinked program loader, never the container.
class RetailElf {
public:
    // SLPS-256.04 has one PT_LOAD. These extents apply only to bytes that
    // passed the retail size and SHA-256 check below.
    static constexpr std::uint32_t file_size = 9974324;
    static constexpr std::uint32_t file_offset = 0x1000;
    static constexpr std::uint32_t guest_base = 0x100000;
    static constexpr std::uint32_t entry_point = 0x10001c;
    static constexpr std::uint32_t initialized_size = 0x97a6b8;
    static constexpr std::uint32_t memory_size = 0xc27c6a;
    static constexpr ::at1::identity::Hash digest{
        0x2f,0x0a,0x3f,0xe2,0xd1,0x05,0x74,0x66,0x0c,0xe2,0x01,0xce,0x67,0x0d,0x4f,0x6e,
        0x74,0x56,0x8e,0x15,0xbe,0x83,0xb9,0xd8,0x79,0xc5,0x8e,0x17,0x17,0xfa,0x5a,0x15};

    static constexpr bool contains_initialized(std::uint32_t address, std::size_t size) noexcept {
        return address >= guest_base && size <= initialized_size && address - guest_base <= initialized_size - size;
    }

    explicit RetailElf(std::span<const std::uint8_t> bytes) {
        if (bytes.size() == file_size && ::at1::identity::sha256(bytes) == digest)
            bytes_ = bytes;
    }

    std::span<const std::uint8_t> bytes() const { return bytes_; }
    std::span<const std::uint8_t> initialized() const {
        return bytes_.empty() ? bytes_ : bytes_.subspan(file_offset, initialized_size);
    }
private:
    std::span<const std::uint8_t> bytes_;
};

}

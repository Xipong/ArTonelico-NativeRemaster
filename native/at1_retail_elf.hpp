#pragma once

#include "at1_sha256.hpp"

namespace ps2 {

// Borrow the exact immutable bytes supplied to the loader. An unsupported
// image yields an empty view, so a digest cannot be reused with another ELF.
class RetailElf {
public:
    explicit RetailElf(std::span<const std::uint8_t> bytes) {
        static constexpr ::at1::identity::Hash expected{
            0x2f,0x0a,0x3f,0xe2,0xd1,0x05,0x74,0x66,0x0c,0xe2,0x01,0xce,0x67,0x0d,0x4f,0x6e,
            0x74,0x56,0x8e,0x15,0xbe,0x83,0xb9,0xd8,0x79,0xc5,0x8e,0x17,0x17,0xfa,0x5a,0x15};
        if (bytes.size() == 9974324 && ::at1::identity::sha256(bytes) == expected)
            bytes_ = bytes;
    }

    std::span<const std::uint8_t> bytes() const { return bytes_; }
private:
    std::span<const std::uint8_t> bytes_;
};

}

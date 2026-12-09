#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

namespace iop_fixture {

struct Imports {
    std::uint32_t offset;
    std::string_view library;
    std::vector<unsigned> ordinals;
};

// A relocatable IRX with loadable code at file offset 0x100 and a returning entry point.
inline std::vector<std::uint8_t> module(std::uint32_t image_size, std::uint32_t entry,
                                        std::span<const Imports> imports) {
    std::vector<std::uint8_t> elf(0x100 + image_size);
    const auto put = [&](std::size_t offset, auto value) { std::memcpy(&elf.at(offset), &value, sizeof value); };
    std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
    put(16, std::uint16_t{0xFF80}); put(18, std::uint16_t{8}); put(20, 1u);
    put(28, 52u); put(40, std::uint16_t{52}); put(42, std::uint16_t{32}); put(44, std::uint16_t{2});
    put(52, 0x70000080u); put(56, 0x80u);  // IOP module header
    put(84, 1u); put(88, 0x100u); put(100, image_size); put(104, image_size);
    put(0x84, entry); put(0x8C, image_size);
    for (const auto &table : imports) {
        const auto start = 0x100 + table.offset;
        put(start, 0x41E00000u); put(start + 8, 0x101u);
        std::memcpy(&elf.at(start + 12), table.library.data(), table.library.size());
        auto stub = start + 20;
        for (auto ordinal : table.ordinals) {
            put(stub, 0x03E00008u);  // jr ra
            put(stub + 4, 0x24000000u | ordinal);
            stub += 8;
        }
    }
    put(0x100 + entry, 0x03E00008u);
    return elf;
}

} // namespace iop_fixture

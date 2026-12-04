#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
namespace at1::source_ui {
// Read-only retail RAM adapter, not a general span validator or native UI API.
// Preserves the original nonzero/32 MiB domain and failed-read sentinels.
class SourceRamView {
    std::span<const std::uint8_t> bytes_;
public:
    explicit SourceRamView(std::span<const std::uint8_t> bytes) noexcept:bytes_(bytes){}
    bool range(std::uint64_t address,unsigned size) const noexcept {
        const auto limit = std::min<std::size_t>(bytes_.size(), 32u * 1024u * 1024u);
        return address != 0 && address <= limit && size <= limit - address;
    }
    std::uint32_t u32(std::uint32_t address) const noexcept {
        if(!range(address,4))return 0xffffffffu;
        return bytes_[address]|(std::uint32_t(bytes_[address+1])<<8)|
            (std::uint32_t(bytes_[address+2])<<16)|(std::uint32_t(bytes_[address+3])<<24);
    }
    unsigned u16(std::uint32_t address) const noexcept {
        return range(address,2)?bytes_[address]|(unsigned(bytes_[address+1])<<8):0xffffu;
    }
};
}

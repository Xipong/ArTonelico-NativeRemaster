#pragma once
#include "at1_native_packets.hpp"
#include <atomic>

namespace at1::native_packets {
inline std::atomic<std::uint64_t> staged_count{0}, sealed_count{0}, taken_count{0};

// An unsupported scratch DMA may consume only part of a bank. Do not
// let its old claims attach to a later transfer; leave the other bank live.
inline void discard_dma_range(unsigned offset, std::size_t bytes) {
    if (!bytes) return;
    hud_packets::discard_range(offset,bytes);
    if (offset >= 2*kBankBytes || bytes > 2*kBankBytes-offset) {
        discard_pending();
        return;
    }
    std::lock_guard lock(mutex);
    const auto last = (offset + bytes - 1)/kBankBytes;
    for (auto i = offset/kBankBytes; i <= last; ++i)
        for (auto &p : pending[i]) p.reset();
}
}

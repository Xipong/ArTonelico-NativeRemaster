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
    const auto first=offset/kBankBytes;
    const auto last=unsigned((offset+bytes-1)/kBankBytes);
    const auto mask=(1u<<first)|(1u<<last);
    if (!(staged_banks.load(std::memory_order_acquire)&mask)) return;
    std::lock_guard lock(mutex);
    for (auto i=first;i<=last;++i) pending[i].clear();
    staged_banks.fetch_and(~mask,std::memory_order_release);
}
}

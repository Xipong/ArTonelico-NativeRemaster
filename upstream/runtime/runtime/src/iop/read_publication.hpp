#pragma once

#include "iop.hpp"
#include "ps2/disc.hpp"

#include <algorithm>
#include <cstddef>

namespace ps2::iop {

// Publish a completed read from a separate host staging buffer, not a guest
// memory-to-memory copy. Callers retain read/error, size and scheduling policy.
// Only a whole ordinary-RAM span may bypass write8's watch/hardware routing.
inline void publish_read(std::uint32_t dst, const std::uint8_t *data, std::size_t bytes) {
    const std::uint32_t p = phys(dst);
    if (!g_watch_hi && p < 0x00800000u && bytes <= 0x00800000u - p) {
        std::uint32_t at = p & (kRamSize - 1);
        // Do not assume a caller's 2 MiB cap: larger admitted spans can cross
        // several RAM mirrors. Copy in store order so the last mirror wins.
        while (bytes) {
            const std::size_t n = std::min<std::size_t>(bytes, kRamSize - at);
            std::memcpy(g_ram + at, data, n);
            data += n;
            bytes -= n;
            at = 0;
        }
    } else {
        // Preserve the original byte dispatch and uint32 address wrap for
        // watches, scratchpad, MMIO and spans leaving the physical RAM window.
        for (std::size_t i = 0; i < bytes; ++i) write8(dst + static_cast<std::uint32_t>(i), data[i]);
    }
}

// A native transaction may bypass whole-request staging only when the complete
// destination is ordinary, unwatched RAM. Preserve the original byte dispatch
// for watches, MMIO, scratchpad, and spans leaving the RAM window.
inline bool read_native_to_iop(std::uint64_t offset, std::uint32_t dst, std::size_t bytes) {
    const std::uint32_t p = phys(dst);
    if (g_watch_hi || p >= 0x00800000u || bytes > 0x00800000u - p) return false;
    return disc::read_native_bytes(offset, bytes, [dst](std::size_t at, const std::uint8_t *data, std::size_t n) {
        publish_read(dst + static_cast<std::uint32_t>(at), data, n);
    });
}

inline void read_disc_to_iop(std::uint32_t sector, std::uint32_t count, std::uint32_t dst) {
    const auto bytes = static_cast<std::size_t>(count) * disc::kSector;
    if (read_native_to_iop(std::uint64_t{sector} * disc::kSector, dst, bytes)) return;
    std::vector<std::uint8_t> data(bytes);
    disc::read(sector, count, data.data());
    publish_read(dst, data.data(), data.size());
}

}

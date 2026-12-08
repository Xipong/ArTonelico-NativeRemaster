#pragma once

#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <array>
#include <cstring>
#include <deque>
#include <string>
#include <utility>

namespace ps2::quick {

constexpr std::uint64_t kMul = 0x9E3779B97F4A7C15ull;

inline std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h = (h ^ v) * kMul;
    return h ^ (h >> 29);
}

// four independent lanes (a multiply each) so that a slice of memory costs a fraction of a millisecond
inline std::uint64_t hash_bytes(const void *data, std::size_t bytes) {
    const std::uint8_t *p = static_cast<const std::uint8_t *>(data);
    std::uint64_t h[4] = {1, 2, 3, 4};
    std::size_t i = 0;
    for (; i + 32 <= bytes; i += 32) {
        std::uint64_t w[4];
        std::memcpy(w, p + i, 32);
        for (int k = 0; k < 4; ++k) {
            h[k] = (h[k] ^ w[k]) * kMul;
            h[k] ^= h[k] >> 31;
        }
    }
    std::uint64_t r = bytes;
    for (; i < bytes; ++i) r = mix(r, p[i]);
    return mix(mix(mix(mix(r, h[0]), h[1]), h[2]), h[3]);
}

// Capture CPU terms on this exact VBlank. A pending device write can supply
// its immutable part of the RAM slice later, without reading a later EE state.
struct FrameDigest {
    std::uint64_t frame;
    std::array<std::uint64_t, 9> suffix;
    std::uint64_t ram_hash{};
    std::optional<OwnedRamSnapshot> snapshot;
    std::string pad_lines;

    std::size_t retained_bytes() const {
        return sizeof(FrameDigest) + pad_lines.capacity() + (snapshot ? snapshot->retained_bytes() : 0);
    }

    std::uint64_t finish() {
        if (snapshot) {
            const auto bytes = snapshot->resolve();
            ram_hash = hash_bytes(bytes.data(), bytes.size());
        }
        auto digest = ram_hash;
        for (const auto term : suffix) digest = mix(digest, term);
        return digest;
    }
};

class DigestSequence {
    std::deque<FrameDigest> pending_;
    std::uint64_t chain_{};
    std::size_t retained_{};
    const std::size_t budget_;
    void consume(FrameDigest &sample, auto &emit) {
        chain_ = mix(chain_, sample.finish());
        emit(sample.frame, sample.pad_lines, chain_);
    }
    void consume_front(auto &emit) {
        auto &sample = pending_.front();
        const auto bytes = sample.retained_bytes();
        consume(sample, emit);
        pending_.pop_front();
        retained_ -= bytes;
    }
public:
    // Bound snapshots and the ordered CPU-only suffix together. A stalled
    // device may consume up to one full EE RAM image before applying pressure.
    explicit DigestSequence(std::size_t budget = kRamSize) : budget_(budget) {}
    std::uint64_t chain() const { return chain_; }
    void drain(bool required, auto emit) {
        while (!pending_.empty()) {
            auto &sample = pending_.front();
            if (!required && sample.snapshot && !sample.snapshot->ready()) break;
            consume_front(emit);
        }
    }
    void sample(std::uint64_t frame, unsigned slices, std::string pads, auto emit) {
        if (!pending_.empty()) drain(false, emit);
        const auto size = kRamSize / slices;
        const auto address = static_cast<std::uint32_t>((frame % slices) * size);
        auto snapshot = snapshot_deferred_ram_region(address, size);
        const auto ram_hash = snapshot ? 0 : hash_bytes(ram_access_range(address, size), size);
        FrameDigest sample{frame, {
            hash_bytes(g_spr, kScratchpadSize), hash_bytes(g_cpu.r, sizeof g_cpu.r),
            hash_bytes(&g_cpu.hi, sizeof g_cpu.hi), hash_bytes(&g_cpu.lo, sizeof g_cpu.lo),
            hash_bytes(g_cpu.f, sizeof g_cpu.f), g_cpu.sa, g_cpu.pc & ~kUnwind, now(), frame},
            ram_hash, std::move(snapshot), std::move(pads)};
        if (pending_.empty() && (!sample.snapshot || sample.snapshot->ready())) consume(sample, emit);
        else {
            const auto bytes = sample.retained_bytes();
            while (!pending_.empty() && retained_ + bytes > budget_) consume_front(emit);
            if (bytes > budget_) consume(sample, emit);
            else {
                pending_.push_back(std::move(sample));
                retained_ += bytes;
            }
        }
    }
    void reset() {
        pending_.clear();
        retained_ = 0;
        chain_ = 0;
    }
};

} // namespace ps2::quick

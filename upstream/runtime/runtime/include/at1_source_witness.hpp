#pragma once

#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <cstring>
#include <span>

namespace ps2::source_witness {
using source_memory_revision::Proof;

struct Hash {
    unsigned address, bytes, expected;
};

// A cached result is valid only when writes to every observed byte
// invalidate this proof. Each immutable witness list owns its own cache.
template<Proof proof, const auto &witnesses>
bool matches() {
    static_assert([] {
        for (const auto &w : witnesses) {
            if (!w.bytes || (!source_memory_revision::covers_code(proof, w.address, w.bytes) &&
                             !source_memory_revision::covers_data(proof, w.address, w.bytes))) return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    return check.matches(source_memory_revision::revision(ram_identity(), proof), [] {
        for (const auto &w : witnesses)
            if (ram_source_hash(w.address, w.bytes) != w.expected) return false;
        return true;
    });
}

struct Guard {
    unsigned address{};
    std::span<const std::uint8_t> bytes;
    bool data{};
};
template<Proof proof>
struct Binding {
    std::span<const Guard> guards;
    bool matches() const noexcept;
};

template<Proof proof>
bool Binding<proof>::matches() const noexcept {
    static source_memory_revision::CachedCheck check;
    static std::span<const Guard> previous;
    if (previous.data() != guards.data() || previous.size() != guards.size()) {
        previous = guards;
        check = {};
    }
    return check.matches(source_memory_revision::revision(ram_identity(), proof), [&] {
        if (guards.empty()) return false;
        for (const auto &guard : guards) {
            const auto bytes = guard.bytes.size();
            if (!bytes || bytes > kRamSize || guard.address > kRamSize - bytes) return false;
            const auto covered = guard.data ? source_memory_revision::covers_data(proof, guard.address, bytes)
                                            : source_memory_revision::covers_code(proof, guard.address, bytes);
            if (!covered || std::memcmp(ram_access_range(guard.address, bytes), guard.bytes.data(), bytes)) return false;
        }
        return true;
    });
}
} // namespace ps2::source_witness

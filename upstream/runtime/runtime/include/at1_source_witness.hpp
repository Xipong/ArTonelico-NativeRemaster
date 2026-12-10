#pragma once

#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <cstring>
#include <span>

namespace ps2::source_witness {
using source_memory_revision::Proof;

// Each proof selects its immutable observations from the same catalogue used
// by the RAM write filter. There is no separately maintained coverage table.
struct Hash {
    Proof proof;
    unsigned address, bytes, expected;
};
inline constexpr Hash hashes[]{
#define AT1_SOURCE_WATCH(kind, proof, address, bytes)
#define AT1_SOURCE_HASH(kind, proof, address, bytes, expected) {Proof::proof, address, bytes, expected},
#include "source_witnesses.inc"
#undef AT1_SOURCE_HASH
#undef AT1_SOURCE_WATCH
};

template<Proof proof>
inline constexpr auto witnesses = [] {
    constexpr auto count=[] {
        unsigned result=0;
        for(const auto &w:hashes)result+=w.proof==proof;
        return result;
    }();
    std::array<Hash,count> result{};
    unsigned index=0;
    for(const auto &w:hashes)if(w.proof==proof)result[index++]=w;
    return result;
}();

template<Proof proof>
bool matches() {
    static_assert(!witnesses<proof>.empty(), "source proof has no observations");
    static source_memory_revision::CachedCheck check;
    return check.matches(source_memory_revision::revision(ram_identity(), proof), [] {
        for (const auto &w : witnesses<proof>)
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

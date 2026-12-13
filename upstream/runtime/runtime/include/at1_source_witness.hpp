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
#define AT1_SOURCE_LITERAL(proof, address, bytes, ...)
#include "source_witnesses.inc"
#undef AT1_SOURCE_LITERAL
#undef AT1_SOURCE_HASH
#undef AT1_SOURCE_WATCH
};

// Group the existing catalogue once. Code and its literal material words
// share one cache entry, invalidated by the same RAM write subscriptions.
inline constexpr auto catalogue=[] {
    std::array<std::span<const Hash>,unsigned(Proof::count)> result{};
    for (const auto &row:hashes) {
        auto &span=result[unsigned(row.proof)];
        if (span.empty()) span={&row,1};
        else {
            if (span.data()+span.size()!=&row) throw "non-contiguous source proof";
            span={span.data(),span.size()+1};
        }
    }
    return result;
}();

struct Literal {
    Proof proof;
    unsigned address,bytes;
    std::array<std::uint64_t,4> words;
};
inline constexpr Literal literals[]{
#define AT1_SOURCE_WATCH(kind, proof, address, bytes)
#define AT1_SOURCE_HASH(kind, proof, address, bytes, expected)
#define AT1_SOURCE_LITERAL(proof, address, bytes, ...) {Proof::proof,address,bytes,{__VA_ARGS__}},
#include "source_witnesses.inc"
#undef AT1_SOURCE_LITERAL
#undef AT1_SOURCE_HASH
#undef AT1_SOURCE_WATCH
};
static_assert([] {
    for(const auto &row:literals)
        if (!source_memory_revision::covers_data(row.proof,row.address,row.bytes) ||
            row.bytes>sizeof(row.words) || row.bytes%8 || catalogue[unsigned(row.proof)].empty()) return false;
    return true;
}());

inline bool matches(Proof proof) noexcept {
    static std::array<source_memory_revision::CachedCheck,catalogue.size()> checks;
    const auto index=unsigned(proof);
    if (index>=checks.size()) return false;
    return checks[index].matches(source_memory_revision::revision(ram_identity(),proof),[=] {
        for (const auto &w:catalogue[index])
            if (ram_source_hash(w.address,w.bytes)!=w.expected) return false;
        for (const auto &row:literals) if(row.proof==proof)
            for(unsigned i=0;i<row.bytes/8;++i)
                if(ld64(row.address+8*i)!=row.words[i]) return false;
        return !catalogue[index].empty();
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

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
    {Proof::font_rectangle,0x58def0,16,{0x3003400000008001ull,0xfffffffffffff551ull}},
    {Proof::ui_bar,0x94b430,16,{0x4400000000008001ull,0x5510}},
    {Proof::ui_border,0x94b400,16,{0xa400000000008001ull,0x5555555510ull}},
    {Proof::ui_strip,0x94b420,16,{0x6400000000008001ull,0x555510ull}},
    {Proof::ui_stq,0x94b580,16,{0xd02a400000008001ull,0x5125125125126ull}},
    {Proof::actor,0xa76e28,24,{0x60ab400000008001ull,0xa0aa400000008001ull,0xffffff5353535316ull}},
    {Proof::ui_leaf,0x9680a8,32,{0xa0ba400000008001ull,0xffffff4343434316ull,
                                0xa0ba400000008001ull,0xffffff4343434316ull}},
    {Proof::glyph_record,0xa76eb0,16,{0xd03e400000008001ull,0xfff4124124124126ull}},
    {Proof::ui_quad_texture,0x968090,24,{0xa0aa400000008001ull,0xffffff5353535316ull,0x4180000045000000ull}},
    {Proof::ui_record_texture,0x94b530,16,{0x60ab400000008001ull,0xffffffffff535361ull}},
    {Proof::surface_rectangle,0x94b540,16,{0x60ab400000008001ull,0xffffffffff535361ull}},
    {Proof::surface_strip,0x94b570,16,{0xa0aa400000008001ull,0x5353535361ull}},
    {Proof::surface_fan,0x40be20,16,{0xc400000000008001ull,0xf43434343610ull}},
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

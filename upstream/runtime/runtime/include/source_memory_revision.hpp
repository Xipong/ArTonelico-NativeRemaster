#pragma once
#include <array>
#include <bit>
#include <cstdint>

namespace ps2::source_memory_revision {
// Source witnesses can be cached only for the EE RAM image served by the
// instrumented stores. Other borrowed buffers are always validated live.
struct Range {
    unsigned begin, end;
    constexpr bool overlaps(unsigned first, std::uint64_t last) const noexcept {
        return first < end && begin < last;
    }
};
enum class Proof : unsigned {
    actor, portrait, encounter_tint, encounter_layout, encounter_packet, hse_owner, hse_dma,
    shop_list, shop_preview, shop_footer, battle_stats_font, battle_burst_font,
    adx_pair, adx_stereo_pair, adx_mono_block, adx_stereo_block, display_source, hip_textures, native_capture, ui_texture,
    ui_mirrored_texture, ui_stretched_texture, ui_tiled_texture, ui_burst_texture, texture_upload, display_texture,
    ui_quad_texture, glyph_upload, glyph_text, glyph_record, backdrop_source, movie_source, ui_record_texture, count,
};
static_assert(static_cast<unsigned>(Proof::count) <= 64);
struct BoundRange {
    Range span;
    Proof proof;
};
// Witnesses are grouped by owner; invalidation must not depend on their
// declaration order. Evaluate the fast rejection envelope at compile time.
template<std::size_t N>
constexpr Range envelope(const BoundRange (&ranges)[N]) noexcept {
    Range result=ranges[0].span;
    for(const auto &range:ranges) {
        if(range.span.begin<result.begin)result.begin=range.span.begin;
        if(range.span.end>result.end)result.end=range.span.end;
    }
    return result;
}
inline constexpr BoundRange code_ranges[] = {
    {{0x106320, 0x10694c}, Proof::display_source},
    {{0x10694c, 0x106a0c}, Proof::hse_dma},
    {{0x10d1ec, 0x10d3b4}, Proof::display_texture},
    {{0x111844, 0x1119f0}, Proof::ui_record_texture},
    {{0x113e98, 0x11449c}, Proof::ui_quad_texture},
    {{0x11449c, 0x114720}, Proof::ui_mirrored_texture},
    {{0x1147e8, 0x114a28}, Proof::ui_texture},
    {{0x10a534, 0x10a7c8}, Proof::texture_upload},
    {{0x114914, 0x114a04}, Proof::encounter_packet},
    {{0x114ccc, 0x114f44}, Proof::ui_stretched_texture},
    {{0x115a28, 0x115cbc}, Proof::ui_burst_texture},
    {{0x11660c, 0x116668}, Proof::encounter_tint},
    {{0x118b58, 0x118b88}, Proof::encounter_layout},
    {{0x11fdd0, 0x120f24}, Proof::ui_tiled_texture},
    {{0x125c00, 0x125d38}, Proof::hse_owner},
    {{0x126328, 0x126f18}, Proof::hse_dma},
    {{0x127a88, 0x1287d8}, Proof::actor},
    {{0x128f2c, 0x12903c}, Proof::actor},
    {{0x12cd90, 0x12d158}, Proof::glyph_record},
    {{0x131708, 0x131a8c}, Proof::glyph_upload},
    {{0x131c2c, 0x131f14}, Proof::glyph_text},
    {{0x133bf8, 0x133e94}, Proof::backdrop_source},
    {{0x134420, 0x134590}, Proof::native_capture},
    {{0x134590, 0x1348d0}, Proof::backdrop_source},
    {{0x14cc18, 0x14d5d8}, Proof::movie_source},
    {{0x109f70, 0x10a064}, Proof::movie_source},
    {{0x10d288, 0x10d3b4}, Proof::movie_source},
    {{0x182cb8, 0x182e68}, Proof::movie_source},
    {{0x183cfc, 0x183d30}, Proof::display_source},
    {{0x18bb2c, 0x18bb80}, Proof::portrait},
    {{0x1af380, 0x1af3ec}, Proof::actor},
    {{0x1b5034, 0x1b52c0}, Proof::actor},
    {{0x1db6e8, 0x1db800}, Proof::hse_owner},
    {{0x32d5b8, 0x32d808}, Proof::hip_textures},
    {{0x32f710, 0x32fa58}, Proof::hip_textures},
    {{0x336480, 0x337098}, Proof::hip_textures},
    {{0x33a060, 0x33b1f0}, Proof::hip_textures},
    {{0x33b238, 0x33b7a8}, Proof::hip_textures},
    {{0x33b9f8, 0x33bba0}, Proof::hip_textures},
    {{0x33cff0, 0x33d190}, Proof::display_source},
    {{0x33d2a8, 0x33d9d0}, Proof::display_source},
    {{0x33ec78, 0x33f350}, Proof::display_source},
    {{0x3bfe58, 0x3bff7c}, Proof::adx_mono_block},
    {{0x3bfeb8, 0x3bff68}, Proof::adx_pair},
    {{0x3c04e8, 0x3c0658}, Proof::adx_stereo_pair},
    {{0x3c0418, 0x3c0674}, Proof::adx_stereo_block},
};
inline constexpr bool covers_code(Proof proof, unsigned address, unsigned bytes) noexcept {
    for (const auto &range : code_ranges)
        if (range.proof == proof && range.span.begin <= address &&
            std::uint64_t(address) + bytes <= range.span.end) return true;
    return false;
}

// Exact immutable data bytes used by a native owner. Keep mutable font fields,
// scales, audio histories and output buffers out of these subscriptions.
inline constexpr BoundRange data_ranges[] = {
    {{0x94b530, 0x94b540}, Proof::ui_record_texture},
    {{0x968090, 0x9680a0}, Proof::ui_quad_texture},
    {{0x40bee0, 0x40bef2}, Proof::battle_stats_font},
    {{0x40bee0, 0x40bef2}, Proof::battle_burst_font},
    {{0x49d6d8, 0x49d7b4}, Proof::battle_burst_font},
    {{0x49da60, 0x49db3c}, Proof::battle_stats_font},
    {{0x592cd0, 0x592cf0}, Proof::hip_textures},
    {{0xa62f40, 0xa62f50}, Proof::hip_textures},
    {{0xa63030, 0xa63050}, Proof::hip_textures},
    {{0xa634b0, 0xa634d4}, Proof::hip_textures},
    {{0xa636b0, 0xa638ac}, Proof::hip_textures},
    {{0xa736c8, 0xa73708}, Proof::adx_pair},
    {{0xa736c8, 0xa73708}, Proof::adx_stereo_pair},
    {{0xa736c8, 0xa73708}, Proof::adx_mono_block},
    {{0xa736c8, 0xa73708}, Proof::adx_stereo_block},
    {{0xa76eb0, 0xa76ec0}, Proof::glyph_record},
};
inline constexpr bool covers_data(Proof proof, unsigned address, unsigned bytes) noexcept {
    for (const auto &range : data_ranges)
        if (range.proof == proof && range.span.begin <= address &&
            std::uint64_t(address) + bytes <= range.span.end) return true;
    return false;
}

struct DescriptorTable {
    unsigned base, records, type_bytes;
    bool all_resources;
    Proof proof;
    static constexpr unsigned stride = 48;
    constexpr unsigned terminator() const noexcept { return base + records * stride; }
    constexpr Range span() const noexcept { return {base, terminator() + 4}; }
    constexpr bool structure_written(unsigned first, std::uint64_t last) const noexcept {
        if (!span().overlaps(first, last)) return false;
        if (Range{base, base + 4}.overlaps(first, last) ||
            Range{base + 16, base + 24}.overlaps(first, last) ||
            Range{terminator(), terminator() + 4}.overlaps(first, last)) return true;
        const auto start = first > base ? (first - base) / stride : 0u;
        for (unsigned i = start, record = base + start * stride;
             i < records && record < last; ++i, record += stride) {
            if ((all_resources && Range{record, record + 4}.overlaps(first, last)) ||
                Range{record + 12, record + 12 + type_bytes}.overlaps(first, last)) return true;
        }
        return false;
    }
};
inline constexpr DescriptorTable descriptor_tables[] = {
    {0x418500, 7, 4, false, Proof::shop_footer},
    {0x41d8d0, 19, 4, true, Proof::shop_preview},
    {0x429510, 77, 2, false, Proof::shop_list},
};
inline constexpr bool watches_page(unsigned page) noexcept {
    const auto first = page << 12, last = first + 4096;
    for (const auto range : code_ranges)
        if (range.span.overlaps(first, last)) return true;
    for (const auto range : data_ranges)
        if (range.span.overlaps(first, last)) return true;
    for (const auto table : descriptor_tables)
        if (table.span().overlaps(first, last)) return true;
    return false;
}

// Reads and actual publications to EE RAM are owned by the EE thread.
inline const void *tracked_ram = nullptr;
inline constinit std::array<std::uint64_t, static_cast<unsigned>(Proof::count)> revisions = [] {
    std::array<std::uint64_t, static_cast<unsigned>(Proof::count)> result{};
    result.fill(1);
    return result;
}();
inline void advance(std::uint64_t &revision) noexcept {
    if (revision) ++revision; // Zero disables caching permanently on overflow.
}
inline void replace_ram(const void *ram) noexcept {
    tracked_ram = ram;
    for (auto &revision : revisions) advance(revision);
}
inline std::uint64_t revision(const void *ram, Proof proof) noexcept {
    return ram && ram == tracked_ram ? revisions[static_cast<unsigned>(proof)] : 0;
}

inline void written(unsigned address, unsigned bytes) noexcept {
    if (!bytes) return;
    const std::uint64_t last = std::uint64_t(address) + bytes;
    std::uint64_t touched = 0;
    constexpr auto code_bound=envelope(code_ranges),data_bound=envelope(data_ranges);
    if (code_bound.overlaps(address, last)) {
        for (const auto &range : code_ranges)
            if (range.span.overlaps(address, last))
                touched |= 1ull << static_cast<unsigned>(range.proof);
    }
    if (data_bound.overlaps(address, last)) {
        for (const auto &range : data_ranges)
            if (range.span.overlaps(address, last))
                touched |= 1ull << static_cast<unsigned>(range.proof);
    }
    if (Range{descriptor_tables[0].base, descriptor_tables[std::size(descriptor_tables)-1].span().end}.overlaps(address, last)) {
        for (const auto &table : descriptor_tables)
            if (table.structure_written(address, last))
                touched |= 1ull << static_cast<unsigned>(table.proof);
    }
    while (touched) {
        advance(revisions[std::countr_zero(touched)]);
        touched &= touched - 1;
    }
}

class CachedCheck {
    std::uint64_t revision_{};
    bool matches_{};
public:
    template<class Verify>
    bool matches(std::uint64_t revision, Verify verify) noexcept {
        if (!revision) return verify();
        if (revision != revision_) {
            matches_ = verify();
            revision_ = revision;
        }
        return matches_;
    }
};
}

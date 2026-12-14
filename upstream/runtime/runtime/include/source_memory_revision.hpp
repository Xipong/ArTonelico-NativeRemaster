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
    resource_lifecycle,
    frame_finish,
    geometry_record, animated_strip,
    actor, portrait, encounter_tint, encounter_layout, encounter_packet,
    shop_list, shop_preview, shop_footer, battle_stats_font, battle_burst_font,
    display_source, hip_textures, native_capture, ui_texture,
    ui_mirrored_texture, ui_stretched_texture, ui_tiled_texture, ui_burst_texture, texture_upload, display_texture,
    ui_quad_texture, glyph_upload, glyph_text, glyph_record, backdrop_source, ui_record_texture,
    font_numbers, font_rectangle, ui_bar, screen_material, ui_border, ui_strip, ui_stq, graphics_boot, field_material, speaker_name, projected_source,
    effect_surface, surface_rectangle, surface_strip, surface_fan, texture_construction, capture_surface, screen_record, ui_leaf, ribbon_source, callback_screen, graphics_sdk, effect_mesh, texture_lifecycle, result_captions, charge_captions, camp_footer, map_captions, count,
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
#define AT1_SOURCE_LITERAL(proof, address, bytes, ...) AT1_SOURCE_WATCH(DATA, proof, address, bytes)
inline constexpr BoundRange code_ranges[] = {
#define AT1_SOURCE_CODE(proof, address, bytes) {{address, address + bytes}, Proof::proof},
#define AT1_SOURCE_DATA(proof, address, bytes)
#define AT1_SOURCE_WATCH(kind, proof, address, bytes) AT1_SOURCE_##kind(proof, address, bytes)
#define AT1_SOURCE_HASH(kind, proof, address, bytes, expected) AT1_SOURCE_WATCH(kind, proof, address, bytes)
#include "source_witnesses.inc"
#undef AT1_SOURCE_HASH
#undef AT1_SOURCE_WATCH
#undef AT1_SOURCE_CODE
#undef AT1_SOURCE_DATA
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
#define AT1_SOURCE_DATA(proof, address, bytes) {{address, address + bytes}, Proof::proof},
#define AT1_SOURCE_CODE(proof, address, bytes)
#define AT1_SOURCE_WATCH(kind, proof, address, bytes) AT1_SOURCE_##kind(proof, address, bytes)
#define AT1_SOURCE_HASH(kind, proof, address, bytes, expected) AT1_SOURCE_WATCH(kind, proof, address, bytes)
#include "source_witnesses.inc"
#undef AT1_SOURCE_HASH
#undef AT1_SOURCE_WATCH
#undef AT1_SOURCE_CODE
#undef AT1_SOURCE_DATA
};
#undef AT1_SOURCE_LITERAL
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
    {0x418500, 7, 4, false, Proof::camp_footer},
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
// Producer caches which hold no payload can be discarded after an EE image
// replacement. Immutable resources already queued for rendering keep their
// own lifetimes; a subsequent source consumer can publish the restored bytes.
inline std::uint64_t ram_generation = 1;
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
    advance(ram_generation);
    for (auto &revision : revisions) advance(revision);
}
inline std::uint64_t revision(const void *ram, Proof proof) noexcept {
    return ram && ram == tracked_ram ? revisions[static_cast<unsigned>(proof)] : 0;
}

// The outer RAM write filter already selects watched pages. Index exact
// intervals within those pages too: normal stores need not scan other owners.
namespace page_ranges {
inline constexpr unsigned shift=12;
constexpr auto page(unsigned address) noexcept { return address>>shift; }
constexpr auto pages_in(Range range) noexcept { return page(range.end-1)-page(range.begin)+1; }
constexpr unsigned count=[] {
    const auto code=envelope(code_ranges).end, data=envelope(data_ranges).end;
    return page((code>data ? code : data)-1)+1;
}();
constexpr unsigned entries=[] {
    unsigned size=0;
    for(const auto &range:code_ranges)size+=pages_in(range.span);
    for(const auto &range:data_ranges)size+=pages_in(range.span);
    return size;
}();
static_assert(entries<=0xffffu);
struct Index {
    std::array<std::uint16_t,count+1> offsets{};
    std::array<BoundRange,entries> ranges{};
};
inline constexpr Index index=[] {
    Index result{};
    const auto visit=[](auto apply) {
        const auto add=[&](const BoundRange &range) {
            for(unsigned p=page(range.span.begin),last=page(range.span.end-1);p<=last;++p)
                apply(p,range);
        };
        for(const auto &range:code_ranges)add(range);
        for(const auto &range:data_ranges)add(range);
    };
    visit([&](unsigned p,const BoundRange &) {++result.offsets[p+1];});
    for(unsigned p=1;p<=count;++p)result.offsets[p]+=result.offsets[p-1];
    auto cursor=result.offsets;
    visit([&](unsigned p,const BoundRange &range) {result.ranges[cursor[p]++]=range;});
    return result;
}();
}

inline void written(unsigned address, unsigned bytes) noexcept {
    if (!bytes) return;
    const std::uint64_t last = std::uint64_t(address) + bytes;
    std::uint64_t touched = 0;
    const auto first_page=page_ranges::page(address);
    if(first_page<page_ranges::count) {
        const auto end_page=(last-1)>>page_ranges::shift;
        const auto limit=end_page<page_ranges::count ? unsigned(end_page)+1 : page_ranges::count;
        const auto &index=page_ranges::index;
        const auto end=index.offsets[limit];
        for(unsigned i=index.offsets[first_page];i<end;++i) {
            const auto &range=index.ranges[i];
            if(range.span.overlaps(address,last))
                touched|=1ull<<static_cast<unsigned>(range.proof);
        }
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

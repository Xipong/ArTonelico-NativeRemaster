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
    adx_pair, adx_stereo_pair, adx_mono_block, adx_stereo_block, display_source, hip_textures, native_capture, ui_texture,
    ui_mirrored_texture, ui_stretched_texture, ui_tiled_texture, ui_burst_texture, texture_upload, display_texture,
    ui_quad_texture, glyph_upload, glyph_text, glyph_record, backdrop_source, movie_source, ui_record_texture,
    font_numbers, font_rectangle, ui_bar, screen_material, ui_border, ui_strip, ui_stq, graphics_boot, field_material, speaker_name, projected_source,
    effect_surface, surface_geometry, texture_construction, capture_surface, screen_record, ui_leaf, ribbon_source, callback_screen, graphics_sdk, effect_mesh, texture_lifecycle, result_captions, charge_captions, camp_footer, model_bounds, count,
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
    {{0x12e070,0x12e1f8},Proof::model_bounds},
    {{0x14f4bc,0x14f7c4},Proof::model_bounds},
    {{0x14fccc,0x14fd2c},Proof::model_bounds},
    {{0x151898,0x151a3c},Proof::model_bounds},
    {{0x341ec0,0x342200},Proof::model_bounds},
    {{0x118c44,0x118c48},Proof::result_captions},
    {{0x180048,0x18004c},Proof::result_captions},
    {{0x18042c,0x180430},Proof::result_captions},
    {{0x180aa4,0x180aa8},Proof::result_captions},
    {{0x322ef0,0x322ef4},Proof::result_captions},
    {{0x324948,0x32494c},Proof::result_captions},
    {{0x3249ac,0x3249b0},Proof::result_captions},
    {{0x115920,0x115924},Proof::charge_captions},
    {{0x118878,0x11887c},Proof::charge_captions},
    {{0x307a20,0x307a24},Proof::charge_captions},
    {{0x307a38,0x307a3c},Proof::charge_captions},
    {{0x307a50,0x307a54},Proof::charge_captions},
    {{0x307b20,0x307b24},Proof::charge_captions},
    {{0x107b5c,0x107b64},Proof::resource_lifecycle},
    {{0x1527d0,0x1527d8},Proof::resource_lifecycle},
    {{0x152b7c,0x152b84},Proof::resource_lifecycle},
    {{0x1537e4,0x15380c},Proof::resource_lifecycle},
    {{0x154138,0x154140},Proof::resource_lifecycle},
    {{0x183d30,0x183d38},Proof::resource_lifecycle},
    {{0x2ce754,0x2ce78c},Proof::resource_lifecycle},
    {{0x2cecc8,0x2cecd0},Proof::resource_lifecycle},
    {{0x106778,0x1067a0},Proof::frame_finish},
    {{0x10681c,0x10682c},Proof::frame_finish},
    {{0x106a0c,0x106b6c},Proof::frame_finish},
    {{0x106b6c,0x106c68},Proof::frame_finish},
    {{0x13a124,0x13a178},Proof::frame_finish},
    {{0x14eea0,0x14eebc},Proof::frame_finish},
    {{0x183dc4,0x183dd4},Proof::frame_finish},
    {{0x33dc68,0x33dd00},Proof::frame_finish},
    {{0x343450,0x343480},Proof::frame_finish},
    {{0x343570,0x3436a8},Proof::frame_finish},
    {{0x110080,0x1102f4},Proof::callback_screen},
    {{0x1115e8,0x111788},Proof::callback_screen},
    {{0x2f2944,0x2f3844},Proof::ribbon_source},
    {{0x169470, 0x16a658}, Proof::animated_strip},
    {{0x16bd04, 0x16bf54}, Proof::animated_strip},
    {{0x135e0c, 0x136384}, Proof::geometry_record},
    {{0x154d84, 0x154e90}, Proof::geometry_record},
    {{0x14ce04,0x14cf30},Proof::graphics_sdk},
    {{0x30c098,0x30c378},Proof::graphics_sdk},
    {{0x14ef5c,0x14efe4},Proof::graphics_sdk},
    {{0x335fb8,0x3360d0},Proof::graphics_sdk},
    {{0x181418,0x18213c},Proof::effect_mesh},
    {{0x1cc874,0x1ccfd0},Proof::effect_mesh},
    {{0x1df3ac,0x1dfa10},Proof::effect_mesh},
    {{0x114a90,0x114ccc},Proof::ui_leaf},
    {{0x114f94,0x1152d8},Proof::ui_leaf},
    {{0x11538c,0x1156c0},Proof::ui_leaf},
    {{0x1104e8, 0x11074c}, Proof::screen_record},
    {{0x111b00, 0x111d2c}, Proof::screen_record},
    {{0x123068, 0x1231a8}, Proof::screen_record},
    {{0x123408, 0x123550}, Proof::screen_record},
    {{0x109a8c, 0x109f70}, Proof::texture_construction},
    {{0x10a064, 0x10a3a8}, Proof::texture_construction},
    {{0x10ae48, 0x10b178}, Proof::texture_construction},
    {{0x155634, 0x15884c}, Proof::projected_source},
    {{0x106320, 0x10694c}, Proof::graphics_boot},
    {{0x3351a8, 0x335e78}, Proof::graphics_boot},
    {{0x182cb8, 0x183cfc}, Proof::capture_surface},
    {{0x30616c, 0x306f94}, Proof::capture_surface},
    {{0x33d6e0, 0x33d9d0}, Proof::capture_surface},
    {{0x10d288, 0x10d3b4}, Proof::capture_surface},
    {{0x109fac, 0x10a064}, Proof::capture_surface},
    {{0x1163ec, 0x1163f0}, Proof::speaker_name},
    {{0x116510, 0x116514}, Proof::speaker_name},
    {{0x116588, 0x11658c}, Proof::speaker_name},
    {{0x117164, 0x117168}, Proof::speaker_name},
    {{0x117638, 0x117648}, Proof::speaker_name},
    {{0x117da4, 0x117db0}, Proof::speaker_name},
    {{0x119060, 0x119078}, Proof::speaker_name},
    {{0x131440, 0x131444}, Proof::speaker_name},
    {{0x13233c, 0x132340}, Proof::speaker_name},
    {{0x13ffb4, 0x13ffbc}, Proof::speaker_name},
    {{0x140064, 0x140068}, Proof::speaker_name},
    {{0x140098, 0x14009c}, Proof::speaker_name},
    {{0x1400c0, 0x1400c4}, Proof::speaker_name},
    {{0x140188, 0x14018c}, Proof::speaker_name},
    {{0x1401e4, 0x1401ec}, Proof::speaker_name},
    {{0x106320, 0x10694c}, Proof::display_source},
    {{0x10d1ec, 0x10d3b4}, Proof::display_texture},
    {{0x109f70, 0x10a064}, Proof::display_texture},
    {{0x10de48, 0x10ec34}, Proof::screen_material},
    {{0x10ed5c, 0x10f0e8}, Proof::screen_material},
    {{0x10f0e8, 0x10f374}, Proof::ui_border},
    {{0x10f4f8, 0x10f6a4}, Proof::ui_strip},
    {{0x10f6a4, 0x10f7e0}, Proof::ui_bar},
    {{0x1120b8, 0x1122a8}, Proof::ui_stq},
    {{0x111844, 0x1119f0}, Proof::ui_record_texture},
    {{0x1119f0, 0x111b00}, Proof::surface_geometry},
    {{0x111f58, 0x1120b8}, Proof::surface_geometry},
    {{0x1122a8, 0x112538}, Proof::surface_geometry},
    {{0x113784, 0x1137f4}, Proof::ui_quad_texture},
    {{0x113e98, 0x11449c}, Proof::ui_quad_texture},
    {{0x11449c, 0x114720}, Proof::ui_mirrored_texture},
    {{0x1147e8, 0x114a28}, Proof::ui_texture},
    {{0x10a534, 0x10a7c8}, Proof::texture_upload},
    {{0x10c5d8, 0x10d148}, Proof::texture_lifecycle},
    {{0x114914, 0x114a04}, Proof::encounter_packet},
    {{0x114ccc, 0x114f44}, Proof::ui_stretched_texture},
    {{0x115a28, 0x115cbc}, Proof::ui_burst_texture},
    {{0x11660c, 0x116668}, Proof::encounter_tint},
    {{0x118b58, 0x118b88}, Proof::encounter_layout},
    {{0x2bf62c, 0x2bf644}, Proof::encounter_layout},
    {{0x119a94, 0x11a22c}, Proof::font_numbers},
    {{0x11fdd0, 0x120f24}, Proof::ui_tiled_texture},
    {{0x127a88, 0x1287d8}, Proof::actor},
    {{0x128f2c, 0x12903c}, Proof::actor},
    {{0x12cd90, 0x12d158}, Proof::glyph_record},
    {{0x131708, 0x131a8c}, Proof::glyph_upload},
    {{0x131c2c, 0x131f14}, Proof::glyph_text},
    {{0x13288c, 0x1329f4}, Proof::font_rectangle},
    {{0x133b5c, 0x134040}, Proof::backdrop_source},
    {{0x109f70, 0x10a064}, Proof::backdrop_source},
    {{0x13427c, 0x134380}, Proof::backdrop_source},
    {{0x134420, 0x134590}, Proof::native_capture},
    {{0x134590, 0x1348d0}, Proof::backdrop_source},
    {{0x134c34, 0x134d30}, Proof::backdrop_source},
    {{0x13520c, 0x135474}, Proof::backdrop_source},
    {{0x2beeec, 0x2beef4}, Proof::backdrop_source},
    {{0x2befd0, 0x2befd8}, Proof::backdrop_source},
    {{0x2cda64, 0x2cda6c}, Proof::backdrop_source},
    {{0x2cdd2c, 0x2cdd34}, Proof::backdrop_source},
    {{0x2d34e8, 0x2d34f0}, Proof::backdrop_source},
    {{0x2d3708, 0x2d3710}, Proof::backdrop_source},
    {{0x30bfc4, 0x30bfcc}, Proof::backdrop_source},
    {{0x30c73c, 0x30c744}, Proof::backdrop_source},
    {{0x2c2800, 0x2c2808}, Proof::backdrop_source},
    {{0x2c6528, 0x2c6530}, Proof::backdrop_source},
    {{0x2c8300, 0x2c8308}, Proof::backdrop_source},
    {{0x2d4184, 0x2d418c}, Proof::backdrop_source},
    {{0x2d4944, 0x2d494c}, Proof::backdrop_source},
    {{0x2d6658, 0x2d6660}, Proof::backdrop_source},
    {{0x2d69b8, 0x2d69c0}, Proof::backdrop_source},
    {{0x2d6d80, 0x2d6d88}, Proof::backdrop_source},
    {{0x30db34, 0x30db3c}, Proof::backdrop_source},
    {{0x14cc18, 0x14d5d8}, Proof::movie_source},
    {{0x1799b0, 0x17c35c}, Proof::effect_surface},
    {{0x109f70, 0x10a064}, Proof::movie_source},
    {{0x10d288, 0x10d3b4}, Proof::movie_source},
    {{0x182cb8, 0x182e68}, Proof::movie_source},
    {{0x183cfc, 0x183d30}, Proof::display_source},
    {{0x18bb2c, 0x18bb80}, Proof::portrait},
    {{0x1af380, 0x1af3ec}, Proof::actor},
    {{0x1b248c,0x1b24c0},Proof::actor},
    {{0x1b427c,0x1b4400},Proof::actor},
    {{0x1b5034, 0x1b52c0}, Proof::actor},
    {{0x14f1b0, 0x14f1f0}, Proof::hip_textures},
    {{0x14f380, 0x14f3c0}, Proof::hip_textures},
    {{0x32d5b8, 0x32d808}, Proof::hip_textures},
    {{0x32f710, 0x32fa58}, Proof::hip_textures},
    {{0x336480, 0x337098}, Proof::hip_textures},
    {{0x33a060, 0x33b1f0}, Proof::hip_textures},
    {{0x33b238, 0x33b7a8}, Proof::hip_textures},
    {{0x33b9f8, 0x33bba0}, Proof::hip_textures},
    {{0x33cff0, 0x33d190}, Proof::display_source},
    {{0x33d2a8, 0x33d9d0}, Proof::display_source},
    {{0x33d6e0, 0x33d9d0}, Proof::effect_surface},
    {{0x33ec78, 0x33f350}, Proof::display_source},
    {{0x3bfe58, 0x3bff7c}, Proof::adx_mono_block},
    {{0x3bfeb8, 0x3bff68}, Proof::adx_pair},
    {{0x3c04e8, 0x3c0658}, Proof::adx_stereo_pair},
    {{0x3c0418, 0x3c0674}, Proof::adx_stereo_block},
    {{0x3d25e8, 0x3d2680}, Proof::font_numbers},
    {{0x3d4950, 0x3d49a8}, Proof::font_numbers},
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
    {{0x592da0,0x592db8},Proof::model_bounds},
    {{0x8c8940,0x8c8950},Proof::model_bounds},
    {{0xa76ef8,0xa76f04},Proof::model_bounds},
    {{0x418560,0x418568}, Proof::camp_footer},
    {{0x418590,0x418598}, Proof::camp_footer},
    {{0x4185c0,0x4185c8}, Proof::camp_footer},
    {{0x4185f0,0x4185f8}, Proof::camp_footer},
    {{0x418620,0x418628}, Proof::camp_footer},
    {{0x94b470,0x94b480},Proof::callback_screen},
    {{0x94b500,0x94b520},Proof::callback_screen},
    {{0xa77ff0, 0xa78000}, Proof::animated_strip},
    {{0xa770d8, 0xa77110}, Proof::geometry_record},
    {{0x9927a8, 0x9927c8}, Proof::geometry_record},
    {{0xa78c40,0xa78c60},Proof::effect_mesh},
    {{0xa23d80,0xa23d88},Proof::effect_mesh},
    {{0x9680a8,0x9680c8},Proof::ui_leaf},
    {{0x9928b0, 0x9928d0}, Proof::field_material},
    {{0x9928d0, 0x9928f0}, Proof::field_material},
    {{0x9929c0, 0x9929e0}, Proof::field_material},
    {{0x9929e0, 0x992a00}, Proof::field_material},
    {{0x992a00, 0x992a20}, Proof::field_material},
    {{0x992a9c, 0x992aa4}, Proof::field_material},
    {{0x40ff80, 0x410c64}, Proof::speaker_name},
    {{0x410cf0, 0x410d2c}, Proof::speaker_name},
    {{0x968110, 0x968114}, Proof::speaker_name},
    {{0x96814c, 0x968150}, Proof::speaker_name},
    {{0x9b1ca0, 0x9b1d32}, Proof::speaker_name},
    {{0x9b2230, 0x9b2240}, Proof::speaker_name},
    {{0x94b490, 0x94b4a0}, Proof::screen_record},
    {{0x94b550, 0x94b560}, Proof::screen_record},
    {{0x573ec0, 0x573ed0}, Proof::screen_record},
    {{0x9927f0, 0x992a70}, Proof::projected_source},
    {{0x40be20, 0x40be30}, Proof::surface_geometry},
    {{0x58def0, 0x58df00}, Proof::font_rectangle},
    {{0x94b1e0, 0x94b2e0}, Proof::screen_material},
    {{0x94b400, 0x94b410}, Proof::ui_border},
    {{0x94b420, 0x94b430}, Proof::ui_strip},
    {{0x94b430, 0x94b440}, Proof::ui_bar},
    {{0x94b580, 0x94b590}, Proof::ui_stq},
    {{0xa76e28, 0xa76e40}, Proof::actor},
    {{0x94b530, 0x94b540}, Proof::ui_record_texture},
    {{0x94b540, 0x94b550}, Proof::surface_geometry},
    {{0x94b570, 0x94b580}, Proof::surface_geometry},
    {{0x9a0b30, 0x9a0b78}, Proof::effect_surface},
    {{0x968090, 0x9680a8}, Proof::ui_quad_texture},
    {{0x40bee0, 0x40bef2}, Proof::battle_stats_font},
    {{0x40bee0, 0x40bef2}, Proof::battle_burst_font},
    {{0x49d6d8, 0x49d7b4}, Proof::battle_burst_font},
    {{0x4a1940, 0x4a1a08}, Proof::charge_captions},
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

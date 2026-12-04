#pragma once

#include "at1_hud_source.hpp"

#include "at1_named_text.hpp"
#include "at1_ui_coordinates.hpp"
#include "at1_ui_layout_data.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace at1::battle_numbers {
inline constexpr unsigned max_digits = 6, max_glyphs = 2*max_digits+1;
inline constexpr unsigned max_width=160, max_height=22;
inline constexpr unsigned texture_descriptor=ps2::at1_tim2_transfer::battle_atlas_descriptor;
enum class Kind : unsigned { stats, burst };
struct Number {
    std::array<char,max_digits> chars{};
    unsigned size{};
    std::string_view text() const { return {chars.data(),size}; }
};
inline std::optional<Number> format(std::int32_t value) {
    if (value < 0) return {};
    Number result;
    const auto [end,error] = std::to_chars(result.chars.data(), result.chars.data()+result.chars.size(), value);
    if (error != std::errc{}) return {};
    result.size = unsigned(end-result.chars.data());
    return result;
}

struct Glyph { unsigned u{}, v{}, width{}, height{}; };
constexpr Glyph glyph(Kind kind,char c) {
    const unsigned index=unsigned(c-'0');
    if (kind==Kind::burst) {
        if (c=='%') return {190,0,21,22};
        return index<10 ? Glyph{19*index,0,19,22} : Glyph{};
    }
    using namespace ps2::at1_tim2_transfer;
    if (c=='/') return {battle_stats_slash_u,battle_stats_slash_v,9,14};
    if (index>=10) return {};
    const auto [u,v]=battle_stats_digit_uv(index);
    return {u,v,9,13};
}
// Origins and scale are the live GS 12.4 coordinates relative to XYOFFSET.
// The stock formatter independently right-aligns the two stat fields.
// The percentage glyph has the original suffix position and glyph advance.
struct Field { Number number; int x{}, y{}, step{}; };
struct PartyAnchor { int left{}, right{}, top{}; }; // live card aperture in source 12.4 units
struct PercentAnchor {
    PartyAnchor party;
    std::uint64_t frame{}, epoch{};
};
struct Row {
    Field current, maximum;
    Kind kind{};
    PercentAnchor placement{};
    unsigned height() const { return kind==Kind::burst ? 22u : 14u; }
    int delimiter_x() const { return current.x+int(current.number.size*(kind==Kind::burst ? 19u : 9u)+1)*current.step; }
    int end_x() const {
        return kind==Kind::burst ? delimiter_x()+21*current.step :
            maximum.x+int(maximum.number.size*9)*current.step;
    }
    unsigned glyphs() const { return current.number.size+1+maximum.number.size; }
    unsigned width() const { return unsigned((end_x()-current.x)/current.step); }
    char scalar(unsigned i) const {
        if (i<current.number.size) return current.number.chars[i];
        if (i==current.number.size) return kind==Kind::burst ? '%' : '/';
        return maximum.number.chars[i-current.number.size-1];
    }
    int x(unsigned i) const {
        if (i<current.number.size) return current.x+int(i*(kind==Kind::burst ? 19u : 9u))*current.step;
        if (i==current.number.size) return delimiter_x();
        return maximum.x+int((i-current.number.size-1)*9)*current.step;
    }
    // The sign packet is emitted before the percentage digits, although it
    // reads after the value. The renderer checks stock order independently.
    unsigned storage_position(unsigned i) const {
        return kind==Kind::burst ? (i==0 ? current.number.size : i-1) : i;
    }
};
// The original list owner submits a complete numeric group before the stock
// formatter or sprite writer runs. The native row and its immutable resource
// owner survive the ordered UI transport. No address in this
// command points into guest RAM, scratchpad, or a generated GIF packet.
struct Sprite {
    std::uint64_t uv0{}, xyz0{}, uv1{}, xyz1{};
};
struct Run {
    std::uint64_t tex0{}, rgbaq{};
    std::array<Sprite,max_digits> sprites{};
    unsigned count{};
    // Numeric runs set ALPHA_1=0x44, then emit a PRIM/TEX0/RGBAQ header and a
    // separate UV/XYZ tag. A sign has one original 80-byte sprite tag. The
    // renderer retires these distinct state transitions after accepting ink.
    bool numeric{};
};
struct Draw {
    Row row;
    std::array<Run,3> runs{}; // current, slash, maximum; or percent, value
    unsigned run_count{};
    hud_source::TextureSource texture{};
    std::uint64_t frame{}, epoch{};
    bool wide{};
    hud_source::ScenePartyTicket party{};
    unsigned party_ordinal{};
    std::uint64_t source_owner{};
};
using Submit = bool (*)(const Draw &);
// Publication transfers the exact raster and ordered material retirement.
// The caller separately commits its source RAM effects in the same list slot.
inline std::atomic<Submit> submitter{nullptr};
inline bool valid(Field field) {
    return field.number.size && field.number.size<=max_digits &&
        field.x>=0 && field.x<16*640 && field.y>=0 && field.y<16*448 &&
        (field.step==12 || field.step==16);
}
inline std::optional<Row> pair(Field current, Field maximum) {
    if (!valid(current) || !valid(maximum) || current.step!=maximum.step || current.y!=maximum.y) return {};
    Row row{current,maximum};
    const int current_right=current.x+int(current.number.size*9)*current.step;
    if (row.end_x()!=current_right+45*current.step || row.end_x()>16*640 ||
        row.width()>max_width || current.y>16*(448-int(row.height())) ||
        maximum.x<row.delimiter_x()+8*current.step) return {};
    return row;
}
// Preserve the stock run, advances and UVs. Apply the party layout gap
// above the visible team's top card, not a per-label offset.
// All live values share the same right anchor, regardless of digit count.
struct PercentOrigin { int x{}, y{}; };
inline std::optional<PercentOrigin> percent_origin(const Row &row) noexcept {
    if (row.kind != Kind::burst || !row.placement.frame || !row.placement.epoch ||
        !valid(row.current) || row.current.step!=16 || row.current.number.size>5) return {};
    const auto [left,right,top]=row.placement.party;
    if (left<0 || right>640*16 || left>=right || top>448*16) return {};
    namespace coords = ui_coordinates::source;
    constexpr auto end=ui_coordinates::Edge::end;
    const auto move=coords::dock_group({row.current.x,row.current.y,row.end_x(),row.current.y+int(row.height())*coords::gs_units},
        {left,0,right,top},coords::AxisDock{end},coords::AxisDock{end,ui_layout::battle_party.burst_gap16});
    if (!move) return {};
    return PercentOrigin{row.current.x+move->dx16,row.current.y+move->dy16};
}

inline std::optional<Row> percentage(Field value, PercentAnchor placement = {}) {
    if (!valid(value) || value.step!=16) return {};
    Row row{value,{},Kind::burst,placement};
    if (row.width()>max_width || value.y>16*(448-int(row.height()))) return {};
    if (row.end_x()>16*640 && !percent_origin(row)) return {};
    return row;
}

// Compose the semantic string before drawing. In the one-cell overlap
// between the slash and a four-digit maximum, the original masks share a
// neutral outline color. Combine that color with GS source-over coverage.
template<class Pixel>
bool paint(const Row &row,Pixel pixel,std::span<std::uint32_t> out) {
    const unsigned width=row.width(), height=row.height();
    if (out.size()!=std::size_t(width)*height) return false;
    std::fill(out.begin(),out.end(),0);
    for (unsigned i=0; i<row.glyphs(); ++i) {
        const auto bounds=glyph(row.kind,row.scalar(i));
        const auto left=unsigned((row.x(i)-row.current.x)/row.current.step);
        if (!bounds.width || left+bounds.width>width || bounds.height>height) return false;
        for (unsigned y=0; y<bounds.height; ++y)
            for (unsigned x=0; x<bounds.width; ++x) {
                const auto color=pixel(bounds.u+x,bounds.v+y);
                if (!(color>>24)) continue;
                auto &dest=out[y*width+left+x];
                const unsigned alpha=color>>24, old_alpha=dest>>24;
                if (alpha>128) return false;
                if (!old_alpha) { dest=color; continue; }
                constexpr std::uint32_t outline=0x323232;
                if ((color&0xffffff)!=outline || (dest&0xffffff)!=outline) return false;
                const unsigned combined=old_alpha+alpha-(old_alpha*alpha+64)/128;
                dest=outline|(combined<<24);
            }
    }
    return true;
}

namespace detail {
inline std::optional<std::u32string> formatted_text(const Row &row, const named_text::Program &pattern) {
    const auto current = row.current.number.text();
    const auto maximum = row.maximum.number.text();
    const std::u32string a(current.begin(), current.end()), b(maximum.begin(), maximum.end());
    const std::array<std::u32string_view, 2> values{a,b};
    const auto count = row.kind == Kind::burst ? 1u : 2u;
    return named_text::render(pattern, std::span(values).first(count));
}

template<class Pixel>
bool paint_formatted(const Row &row, std::u32string_view text, Pixel pixel, std::span<std::uint32_t> out) {
    // Explicit alternate patterns use the available glyph advances. Keep the
    // entire line inside the original draw extent and align it at the right.
    const auto width = row.width(), height = row.height();
    std::array<Glyph, named_text::max_pattern_scalars> glyphs{};
    if (out.size() != std::size_t(width)*height || text.size() > glyphs.size()) return false;
    unsigned text_width = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto scalar = text[i];
        if (scalar > 0x7f) return false;
        auto &cell = glyphs[i];
        cell = scalar == U' ' ? Glyph{0,0,row.kind == Kind::burst ? 6u : 3u,0} :
                               glyph(row.kind, static_cast<char>(scalar));
        if (!cell.width || cell.width > width-text_width || cell.height > height) return false;
        text_width += cell.width;
    }
    std::fill(out.begin(), out.end(), 0);
    unsigned left = width - text_width;
    for (const auto &cell : std::span(glyphs).first(text.size())) {
        for (unsigned y = 0; y < cell.height; ++y) {
            for (unsigned x = 0; x < cell.width; ++x) {
                const auto color = pixel(cell.u+x,cell.v+y);
                if ((color>>24) > 128) return false;
                if (color>>24) out[y*width+left+x] = color;
            }
        }
        left += cell.width;
    }
    return true;
}
}

template<class Pixel>
bool paint_display(const Row &row, const named_text::Program *format, Pixel pixel, std::span<std::uint32_t> out) {
    if (format) {
        const auto text = detail::formatted_text(row, *format);
        bool changed = text && text->size() != row.glyphs();
        if (text && !changed)
            for (unsigned i = 0; i < row.glyphs(); ++i) changed |= (*text)[i] != char32_t(row.scalar(i));
        if (changed && detail::paint_formatted(row, *text, pixel, out)) return true;
    }
    return paint(row, pixel, out);
}

}

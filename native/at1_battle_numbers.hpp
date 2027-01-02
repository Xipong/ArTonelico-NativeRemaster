#pragma once

#include "at1_hud_source.hpp"
#include "ps2/gs_types.hpp"

#include "ps2/named_text.hpp"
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
    float x_scale=::at1::camera::wide_x_scale; // source-latched, not the renderer's later frame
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
};
// Authenticated rows are in increasing X order. Only rows with
// intersecting source cells need an atlas overlap-composition proof.
inline bool has_glyph_overlap(const Row &row) {
    auto right=row.current.x;
    for(unsigned i=0;i<row.glyphs();++i) {
        const auto left=row.x(i);
        if(left<right)return true;
        right=left+int(glyph(row.kind,row.scalar(i)).width)*row.current.step;
    }
    return false;
}
// In 4:3 the camera owns the position until the suffix crosses the edge.
// Its right edge is fixed relative to the gauge regardless of digit count.
inline constexpr int classic_burst_dx(int right16) noexcept {
    namespace coords=ui_coordinates::source;
    return std::min(0,coords::width*coords::gs_units-right16);
}
// The original slash can overlap the first cell of the maximum by one
// logical pixel. In the wide layout keep one pixel of breathing room
// between both runs without moving the card's right-aligned maximum.
// This is paint placement only; the original row still owns retirement.
inline Row display_row(const Row &source, bool wide) {
    if (!wide && source.kind==Kind::burst && source.placement.x_scale==camera::classic_x_scale) {
        auto row=source;
        row.current.x+=classic_burst_dx(source.end_x());
        return row;
    }
    if (!wide || source.kind!=Kind::stats) return source;
    auto row=source;
    const auto slash_width=int(glyph(source.kind,'/').width)*source.current.step;
    const auto slash_right=source.delimiter_x()+slash_width;
    // Reserve the complete four-digit column for every row, so HP/MP
    // slashes with different digit counts still line up down the card.
    const auto maximum_start=source.end_x()-4*slash_width;
    const auto move=std::max(0,slash_right+source.current.step-maximum_start);
    row.current.x-=std::min(move,source.current.x);
    return row;
}
struct Draw {
    Row row;
    std::uint32_t tint{};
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
// A close camera can carry the entire Burst run beyond the classic
// viewport. Keep its authored canvas inside the source paint domain.
// percentage() still requires a live party anchor for any overhang.
inline constexpr int burst_canvas_limit=2048;
inline bool valid(Field field, Kind kind=Kind::stats) {
    return field.number.size && field.number.size<=max_digits &&
        field.x>=0 && field.x<16*(kind==Kind::burst ? burst_canvas_limit : 640) && field.y>=0 && field.y<16*448 &&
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
// Keep the retail silhouette: centered number above the vertical gauge.
// In 16:9 this is ~86% across, with the gauge top 40% down (source y180).
// Reserve the right margin for the longest supported width, not the live
// digit count, so value changes never shift the gauge or the center line.
struct BurstPanel {
    static constexpr int center=627, top=180, gauge_width=26, gauge_height=141;
    static constexpr int gap=ui_layout::battle_party.burst_gap16/ui_coordinates::source::gs_units;
    static constexpr int max_ink_width=19*max_digits+22;
    static constexpr int safe_right=632;
    static constexpr int center_x(float scale) noexcept {
        namespace coords=ui_coordinates::source;
        if (!(scale>0.f && scale<::at1::camera::classic_x_scale)) return center;
        return int(std::min(double(center),coords::original_x(safe_right,coords::Anchor::center,scale)-max_ink_width/2));
    }
    static constexpr int gauge_left(float scale) noexcept {return center_x(scale)-gauge_width/2;}
};
inline bool valid_percent_anchor(const PercentAnchor &anchor) noexcept {
    namespace coords = ui_coordinates::source;
    const auto [left,right,top]=anchor.party;
    return anchor.frame && anchor.epoch && anchor.x_scale>0.f && anchor.x_scale<=camera::classic_x_scale &&
        left>=0 && right<=coords::width*coords::gs_units && left<right &&
        top>=0 && top<=coords::height*coords::gs_units;
}
struct PercentOrigin { int x{}, y{}; };
inline std::optional<PercentOrigin> percent_origin(const Row &row) noexcept {
    namespace coords = ui_coordinates::source;
    const auto scale=row.placement.x_scale;
    if (row.kind!=Kind::burst || !valid(row.current,row.kind) || row.current.step!=16 ||
        !valid_percent_anchor(row.placement) || scale==camera::classic_x_scale) return {};
    return PercentOrigin{(BurstPanel::center_x(scale)-int(row.width())/2)*coords::gs_units,
                         (BurstPanel::top-BurstPanel::gap-int(row.height()))*coords::gs_units};
}

inline std::optional<Row> percentage(Field value, PercentAnchor placement = {}) {
    if (!valid(value,Kind::burst) || value.step!=16) return {};
    Row row{value,{},Kind::burst,placement};
    if (row.width()>max_width || value.y>16*(448-int(row.height()))) return {};
    if (row.end_x()>16*burst_canvas_limit || (classic_burst_dx(row.end_x()) && !valid_percent_anchor(placement))) return {};
    return row;
}

// Exact list provenance authenticates the dock; the optional window ticket
// only authorizes later movement of the assembled roster with its meter.
inline bool current_percent_placement(const Draw &draw) noexcept {
    const auto &placement=draw.row.placement;
    return draw.wide==(placement.x_scale<camera::classic_x_scale) &&
        placement.frame==draw.frame && placement.epoch==draw.epoch &&
        (!draw.party.invocation || (draw.party.frame==draw.frame && draw.party.epoch==draw.epoch));
}
inline bool valid(const Draw &draw) {
    const auto &row=draw.row;
    const auto field=[&](const Field &f) {
        return valid(f,row.kind) && f.step==16 && !(f.x&15) && !(f.y&15) &&
            std::all_of(f.number.chars.begin(),f.number.chars.begin()+f.number.size,
                        [](char c){return c>='0' && c<='9';});
    };
    if (!draw.frame || !draw.epoch || !field(row.current) ||
        (row.kind!=Kind::stats && row.kind!=Kind::burst)) return false;
    const auto &atlas=draw.texture;
    if (atlas.surface ||
        atlas.image!=ps2::scene_source::ImageSource{texture_descriptor,0,0} ||
        atlas.palette.image.object!=texture_descriptor || atlas.palette.image.part!=1 ||
        atlas.palette.first || atlas.palette.count!=256 ||
        atlas.palette.order!=ps2::scene_source::PaletteSource::Order::index8) return false;
    const bool burst=row.kind==Kind::burst;
    const bool dock=current_percent_placement(draw);
    if (burst ? (!percentage(row.current,dock ? row.placement : PercentAnchor{}) ||
        row.maximum.number.size) :
        (!field(row.maximum) || !pair(row.current,row.maximum))) return false;
    const auto tex0=atlas.tex0;
    const auto psm=unsigned(tex0>>20)&63u;
    const auto alpha=draw.tint>>24;
    return ps2::gs::is_eight(psm) && ((tex0>>26)&15u)==8 && ((tex0>>30)&15u)==7 &&
        ((tex0>>34)&7u)==1 && !((tex0>>51)&1023u) && (tex0>>61)<=1 && alpha && alpha<=128;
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
inline std::optional<std::u32string> formatted_text(const Row &row, const ::ps2::named_text::Program &pattern) {
    const auto current = row.current.number.text();
    const auto maximum = row.maximum.number.text();
    const std::u32string a(current.begin(), current.end()), b(maximum.begin(), maximum.end());
    const std::array<std::u32string_view, 2> values{a,b};
    const auto count = row.kind == Kind::burst ? 1u : 2u;
    return ::ps2::named_text::render(pattern, std::span(values).first(count));
}

template<class Pixel>
bool paint_formatted(const Row &row, std::u32string_view text, Pixel pixel, std::span<std::uint32_t> out) {
    // Explicit alternate patterns use the available glyph advances. Keep the
    // entire line inside the original draw extent and align it at the right.
    const auto width = row.width(), height = row.height();
    std::array<Glyph, ::ps2::named_text::max_pattern_scalars> glyphs{};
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
bool paint_display(const Row &row, const ::ps2::named_text::Program *format, Pixel pixel, std::span<std::uint32_t> out) {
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

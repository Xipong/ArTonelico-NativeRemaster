#pragma once
// Owned native UI assets and geometry. Source replacements carry explicit
// paint bounds, depth and opacity; the renderer never replays source commands.
#include "at1_ui_coordinates.hpp"
#include "at1_image_data.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <compare>
#include <cstdint>
#include <cstring>
#include <span>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <vector>

namespace at1::native_ui {
using HighGlyph = std::array<std::uint8_t, 96 * 48>;
struct Glyph {
    std::array<std::uint8_t, 24 * 12> alpha4{}; // low nibble = left pixel
    int advance = 0;
    // Immutable catalog-owned detail. Metrics and logical 24px tile stay fixed.
    std::shared_ptr<const HighGlyph> high{};
};
using Raster = bool (*)(char32_t, Glyph &);
struct Quad {
    int x{}, y{}, size = 14; Glyph glyph;
    // Fractional logical X survives layout and atlas transport. Raster bounds
    // use x=floor(origin); no display scale is applied at this boundary.
    unsigned fraction24{};
};
inline std::int64_t origin24(const Quad &q) { return std::int64_t(q.x)*24+q.fraction24; }
inline std::int64_t right24(const Quad &q) { return origin24(q)+std::int64_t(q.size)*24; }
inline void position24(Quad &q, std::int64_t x) {
    q.x=int(ui_coordinates::source::floor_div(x,24));q.fraction24=unsigned(x-std::int64_t(q.x)*24);
}
inline bool valid_quad(const Quad &q, unsigned width, unsigned height) {
    return q.size==14 && q.x>=0 && q.y>=0 && q.fraction24<24 &&
        right24(q)<=std::int64_t(width)*24 && q.y<=int(height)-14;
}
struct SourcePaint {
    // Logical source 12.4 positions, without the retail projection origin.
    int x0{},y0{},x1{},y1{};
    unsigned depth{},opacity{};
    bool clip_to_surface = false;
    bool operator==(const SourcePaint &) const = default;
};
// A text draw transports outlines and authored geometry, never a dense image.
 // Origins are signed 1/1536 logical pixel units; one texel occupies cell_x/y
 // units. The source 4x lattice has a step of 384 in those same units.
enum class OutlineMode : unsigned { area, label, speaker };
struct InkGlyph {
    std::shared_ptr<const HighGlyph> tile;
    int x{},y{},cell_x{},cell_y{};
    unsigned x0{},y0{},x1{},y1{};
    std::uint32_t rgba{};
};
struct InkGeometry {
    OutlineMode mode{};
    std::vector<InkGlyph> glyphs;
    unsigned max_label_alpha4{};
};
struct ColorRect {
    unsigned x0{}, y0{}, x1{}, y1{};
    std::uint32_t rgba{};
};
enum class VisualProducer : std::uint8_t { none, dialogue, menu_label, inventory_label, system_menu,
    texture_label, battle_numbers, party, speaker_name };
// Stable identity comes from the native author. It never contains image
// content, screen coordinates, a source frame number or a renderer ordinal.
struct VisualOwner {
    VisualProducer producer{};
    std::uint64_t object{},part{};
    explicit operator bool() const noexcept { return producer!=VisualProducer::none; }
    auto operator<=>(const VisualOwner &) const = default;
};
inline constexpr std::uint32_t neutral_tint=0x80808080u;

// Catalog raster data is immutable after preparation. Every draw retains the
// same allocation, including when a later scene replaces the whole catalog.
struct CaptionRaster : image::Data {
    CaptionRaster(std::vector<std::uint32_t> source,unsigned w,unsigned h,image::ArtProfile sampling) {
        width=w;height=h;format=4;art_profile=sampling;
        for(auto pixel:source)max_alpha=std::max(max_alpha,pixel>>24);
        blocks=std::move(source);
    }
    unsigned max_alpha{};
};

inline std::uint32_t tint_pixel(std::uint32_t pixel,std::uint32_t tint) {
    if(tint==neutral_tint)return pixel;
    std::uint32_t result{};
    for(unsigned shift=0;shift<32;shift+=8) {
        const auto channel=((pixel>>shift)&255u)*((tint>>shift)&255u)/128;
        result|=std::min(255u,channel)<<shift;
    }
    return result;
}

struct Canvas {
    int x{}, y{};
    unsigned width{}, height{};
    // Straight RGB; alpha uses the explicit 0..128 UI opacity domain.
    // Row-major dense pixels: (width*raster_scale) x (height*raster_scale).
    std::vector<std::uint32_t> rgba;
    // Geometry remains in logical source pixels.
    unsigned raster_scale = 1;
    // Optional native glyph commands. No full-page CPU raster is allocated.
    // Dense caption producers leave these empty.
    std::vector<Quad> glyphs{};
    unsigned glyph_opacity = 128;
    bool glyph_mode = false;
    // A replacement keeps the source paint bounds for owner matching and
    // admission under the source blend/depth material.
    std::optional<SourcePaint> source_paint{};
    // An authored native presentation may place a complete row elsewhere in
    // the wide PC scene. Canonical framebuffer writes keep x/y, and ordinary
    // canvases leave this empty. The scene owner still checks its viewport and
    // scissor before applying these owned logical coordinates.
    std::optional<std::array<int,2>> wide_origin{};
    std::shared_ptr<const InkGeometry> ink{};
    unsigned ink_opacity=128;
    std::uint32_t ink_rgb{};
    // Ordered, untextured chrome behind the glyphs. Both share the canvas fade.
    std::vector<ColorRect> chrome{};
    VisualOwner visual_owner{};
    std::shared_ptr<const CaptionRaster> caption{};
    std::uint32_t tint=neutral_tint;

    std::span<const std::uint32_t> pixels() const {
        return caption ? std::span(caption->blocks.data(),caption->blocks.size()) : std::span(rgba);
    }
    void retain_caption(image::ArtProfile sampling=image::ArtProfile::original_filter) {
        if(!rgba.empty())caption=std::make_shared<const CaptionRaster>(std::exchange(rgba,{}),
            width*raster_scale,height*raster_scale,sampling);
    }
};
// The source transfers the completed canvas to the ordered renderer.
using Submit = bool (*)(Canvas);
// Configure only at renderer startup, before EE execution. Tests can install
// controlled font/render boundaries without substituting the layout consumer.
inline std::atomic<Submit> submitter{nullptr};
inline std::atomic<Raster> rasterizer{nullptr};
// Optional immutable PC font published only by the authenticated caption
// catalog loader. One complete ASCII/Russian family, never per-glyph fallback.
inline std::atomic<Raster> pc_caption_rasterizer{nullptr};
inline void install(Submit submit, Raster raster) {
    rasterizer.store(raster, std::memory_order_release);
    submitter.store(submit, std::memory_order_release);
}
inline bool available() { return submitter.load() && rasterizer.load(); }
inline bool high_glyphs(const Canvas &c) { return !c.glyphs.empty() && bool(c.glyphs.front().glyph.high); }
inline bool valid_glyphs(const Canvas &c) {
    if (!c.rgba.empty() || c.ink || c.glyph_opacity > 128 || c.glyphs.size() > 540) return false;
    if (c.chrome.size() > 40 || (!c.chrome.empty() && bool(c.source_paint))) return false;
    for (const auto &r : c.chrome)
        if (r.x0 >= r.x1 || r.y0 >= r.y1 || r.x1 > c.width || r.y1 > c.height || (r.rgba >> 24) > 128)
            return false;
    for (const auto &q : c.glyphs)
        if (bool(q.glyph.high) != high_glyphs(c) || !valid_quad(q,c.width,c.height)) return false;
    return true;
}
inline bool valid_outline(const Canvas &c) {
    if(!c.ink || c.ink_rgb>0xffffffu || !c.rgba.empty() || !c.glyphs.empty() || c.glyph_mode ||
       c.source_paint || c.raster_scale!=4 ||
       c.ink_opacity>128 || c.ink->glyphs.empty() || c.ink->glyphs.size()>540 ||
       unsigned(c.ink->mode)>unsigned(OutlineMode::speaker))return false;
    for(const auto &g:c.ink->glyphs)
        if(!g.tile || g.cell_x<1 || g.cell_x>(c.ink->mode==OutlineMode::area?1280:1536) || g.cell_y<1 || g.cell_y>(c.ink->mode==OutlineMode::area?1280:1536) ||
           g.x < -7000000 || g.x > 7000000 || g.y < -7000000 || g.y > 7000000 ||
           g.x0>=g.x1 || g.y0>=g.y1 || g.x1>96 || g.y1>96 || (g.rgba>>24)>128)
            return false;
    return true;
}
inline bool valid_source_paint(const Canvas &c) {
    if(!c.source_paint)return true;
    const auto &p=*c.source_paint;
    return !c.glyph_mode && p.opacity && p.opacity<=128 &&
        p.x0>=0 && p.y0>=0 && p.x0<p.x1 && p.y0<p.y1 && p.x1<=2048*16 && p.y1<=2048*16;
}
// Dialogue ink can cover the complete authored source area. The PC settings
// page keeps its own layout; it does not bound other canvas producers.
inline constexpr unsigned max_canvas_width = ui_coordinates::source::width;
inline constexpr unsigned max_canvas_height = ui_coordinates::source::height;
inline bool valid(const Canvas &c) {
    const bool placement=!c.wide_origin || (c.width<=max_canvas_width && c.height<=max_canvas_height &&
        (*c.wide_origin)[0]>=-int(max_canvas_width) && (*c.wide_origin)[1]>=0 &&
        (*c.wide_origin)[0]<=2*int(max_canvas_width)-int(c.width) &&
        (*c.wide_origin)[1]<=int(max_canvas_height)-int(c.height));
    if(c.caption && (!c.rgba.empty() || !c.glyphs.empty() || c.glyph_mode || c.ink ||
        (c.tint>>24)>128))return false;
    if(!c.caption && c.tint!=neutral_tint)return false;
    return placement && (c.glyph_mode || c.chrome.empty()) && valid_source_paint(c) && (c.raster_scale == 1 || c.raster_scale == 2 || c.raster_scale == 4) &&
        c.width && c.width <= max_canvas_width && c.height && c.height <= max_canvas_height &&
        c.x >= 0 && c.y >= 0 && c.x <= 2048 - int(c.width) && c.y <= 2048 - int(c.height) &&
        (c.ink ? valid_outline(c) : c.glyph_mode ? valid_glyphs(c) :
            (c.glyphs.empty() && c.pixels().size() == std::size_t(c.width) * c.height * c.raster_scale * c.raster_scale));
}
// Native UI writes color only. Its target names one allocated image, its
// logical extent, the inclusive clipping rectangle and the alpha write policy.
struct CanvasTarget {
    std::uint64_t color_resource{};
    unsigned width{},height{},left{},top{},right{},bottom{};
    bool preserve_alpha{};

    bool intersects(const Canvas &c) const {
        if (unsigned(c.x)<=right && unsigned(c.y)<=bottom &&
            unsigned(c.x)+c.width>left && unsigned(c.y)+c.height>top &&
            left<=right && top<=bottom) return true;
        // A clipped source run can lie entirely outside the canonical
        // scissor. Keep its wide placement for scene_canvas, which maps the
        // widened source chart and performs the final physical scissor test.
        if (!c.wide_origin || !c.source_paint || !c.source_paint->clip_to_surface ||
            left || right<max_canvas_width-1) return false;
        const auto [x,y]=*c.wide_origin;
        return x>=0 && unsigned(x)+c.width<=2*max_canvas_width &&
            y>=0 && unsigned(y)>=top && unsigned(y)+c.height-1<=bottom;
    }
    const char *refusal(const Canvas &c) const {
        if(!color_resource || !width || !height)return "missing-native-surface";
        if(!valid(c))return "invalid-canvas";
        if(!(c.source_paint && c.source_paint->clip_to_surface) &&
           (unsigned(c.x)+c.width>width || unsigned(c.y)+c.height>height))return "surface-bounds";
        if(c.caption ? c.caption->max_alpha*(c.tint>>24)/128>128 :
           std::any_of(c.rgba.begin(),c.rgba.end(),[](auto pixel){return (pixel>>24)>128;}))
            return "opacity-domain";
        return nullptr;
    }
};

// Owned glyph-atlas transport. Header: tile columns, quad offset, atlas offset,
// opacity (high mode adds side=96). Each 16x16 logical tile has {reference offset,count}; each quad is
// {x24,y24,glyph index}; positions are fixed24 logical pixels, never rounded
// glyph origins. A deduplicated 24px/96px alpha4 glyph uses 72/1152 words.
// Offsets are relative words, never producer pointers. Build before publication.
// Storage words are little-endian packed alpha4. The native source glyph
// stream and the window painter both consume these very same words.
inline void append_glyph_words(std::vector<std::uint32_t> &out,const Glyph &glyph) {
    const auto *bytes=glyph.high?glyph.high->data():glyph.alpha4.data();
    const auto size=glyph.high?glyph.high->size():glyph.alpha4.size();
    static_assert(std::endian::native==std::endian::little);
    const auto offset=out.size();
    out.resize(offset+size/4);
    std::memcpy(out.data()+offset,bytes,size);
}
// Packet-local interning: identities of immutable catalog tiles are checked in
// constant expected time. Non-catalog tiles are hashed in full once per distinct
// pointer; hash collisions still require exact equality. No pointer outlives
// the packet's source glyphs, and first-occurrence order is stable.
class GlyphIndex {
    std::unordered_map<const HighGlyph *,unsigned> identities_;
    std::unordered_multimap<std::uint64_t,unsigned> contents_;
    std::vector<const Glyph *> glyphs_;
    static std::uint64_t hash(const Glyph &g) noexcept {
        const auto *p=g.high?g.high->data():g.alpha4.data();
        const auto n=g.high?g.high->size():g.alpha4.size();
        std::uint64_t h=1469598103934665603ull^n;
        for(std::size_t i=0;i<n;i+=8) {
            std::uint64_t word;std::memcpy(&word,p+i,sizeof(word));
            h=(h^word)*1099511628211ull;
        }
        return h;
    }
public:
    explicit GlyphIndex(std::size_t count) {
        identities_.reserve(count);contents_.reserve(count);glyphs_.reserve(count);
    }
    const std::vector<const Glyph *> &glyphs() const noexcept {return glyphs_;}
    unsigned intern(const Glyph &g) {
        if(g.high)if(const auto it=identities_.find(g.high.get());it!=identities_.end())return it->second;
        const auto key=hash(g);
        const auto [first,last]=contents_.equal_range(key);
        for(auto it=first;it!=last;++it) {
            const auto &old=*glyphs_[it->second];
            if(bool(old.high)!=bool(g.high))continue;
            if(g.high?*old.high==*g.high:old.alpha4==g.alpha4) {
                if(g.high)identities_.emplace(g.high.get(),it->second);
                return it->second;
            }
        }
        const auto index=unsigned(glyphs_.size());
        glyphs_.push_back(&g);contents_.emplace(key,index);
        if(g.high)identities_.emplace(g.high.get(),index);
        return index;
    }
};
// Direct source-area filtering can sum per-glyph integrals only when actual
// nonzero ink cells do not overlap. Prove that in exact 1/48 logical-pixel units;
// ambiguous overlap retains the existing max-coverage dense-grid path.
struct HighInkBounds { int x0=96,y0=96,x1=0,y1=0; };
inline HighInkBounds high_ink_bounds(const HighGlyph &glyph) {
    HighInkBounds ink;
    // Only row extremes can affect a bounding box. Read packed alpha bytes,
    // skipping the empty border without visiting every interior nibble.
    for(int y=0;y<96;++y) {
        const auto *row=glyph.data()+y*48;
        int first=0;
        while(first<48 && row[first]==0) ++first;
        if(first==48) continue;
        int last=47;
        while(last>first && row[last]==0) --last;
        const int left=first*2+((row[first]&15)==0);
        const int right=last*2+((row[last]&240)!=0)+1;
        ink.x0=std::min(ink.x0,left);ink.x1=std::max(ink.x1,right);
        ink.y0=std::min(ink.y0,y);ink.y1=y+1;
    }
    return ink;
}

// Reuse the glyph stream's interned tiles and spatial bins. Every ink box
// is inside its 14px quad, so intersecting boxes must share at least one bin.
inline bool direct_high_coverage(const Canvas &c,std::span<const Glyph *const> atlas,
                                 std::span<const unsigned> indices,std::span<const unsigned> stream,
                                 unsigned tiles) {
    std::vector<HighInkBounds> ink;
    ink.reserve(atlas.size());
    for(const auto *g:atlas)ink.push_back(high_ink_bounds(*g->high));
    std::vector<HighInkBounds> boxes;
    boxes.reserve(c.glyphs.size());
    for(unsigned i=0;i<c.glyphs.size();++i) {
        const auto &q=c.glyphs[i];
        const auto &b=ink[indices[i]];
        const int x=int(origin24(q)*2),y=q.y*48;
        boxes.push_back({x+b.x0*7,y+b.y0*7,x+b.x1*7,y+b.y1*7});
    }
    for(unsigned t=0;t<tiles;++t) {
        const unsigned slot=5+2*t;
        const auto refs=stream.subspan(stream[slot],stream[slot+1]);
        for(unsigned i=0;i<refs.size();++i) {
            const auto &b=boxes[refs[i]];
            if(b.x0>=b.x1 || b.y0>=b.y1)continue;
            for(unsigned j=0;j<i;++j) {
                const auto &other=boxes[refs[j]];
                if(std::max(b.x0,other.x0)<std::min(b.x1,other.x1) &&
                   std::max(b.y0,other.y0)<std::min(b.y1,other.y1))return false;
            }
        }
    }
    return true;
}
inline bool make_glyph_stream(const Canvas &c, std::vector<std::uint32_t> &out, bool &direct_high) {
    if (!c.glyph_mode || !valid(c)) return false;
    const unsigned columns = (c.width + 15)/16, rows = (c.height + 15)/16;
    const bool high = high_glyphs(c);
    const unsigned header = high ? 5u : 4u;
    GlyphIndex interner(c.glyphs.size());
    std::vector<unsigned> indices;
    indices.reserve(c.glyphs.size());
    for(const auto &q:c.glyphs)indices.push_back(interner.intern(q.glyph));
    const auto &atlas=interner.glyphs();
    const unsigned tiles=columns*rows;
    std::vector<unsigned> counts(tiles), cursors(tiles);
    // A 14px quad intersects at most four 16px buckets. Build the same
    // row-major lists by visiting only those buckets, not every page tile
    // for every glyph. Quad iteration preserves original reference order.
    for(const auto &q:c.glyphs)
        for(unsigned ty=unsigned(q.y)/16;ty<=unsigned(q.y+13)/16;++ty)
            for(unsigned tx=unsigned(q.x)/16;tx<=unsigned((right24(q)-1)/(16*24));++tx)
                ++counts[ty*columns+tx];
    unsigned words=header+tiles*2;
    for(unsigned n:counts) words+=n;
    const std::size_t final_words=std::size_t(words)+c.glyphs.size()*3+
        atlas.size()*(high?1152u:72u);
    if(final_words>700000) return false;
    std::vector<std::uint32_t> next;
    next.reserve(final_words);
    next.resize(words);
    next[0]=columns;next[3]=c.glyph_opacity;
    if(high) next[4]=96;
    unsigned offset=header+tiles*2;
    for(unsigned t=0;t<tiles;++t) {
        next[header+t*2]=offset;next[header+t*2+1]=counts[t];
        cursors[t]=offset;offset+=counts[t];
    }
    for(unsigned i=0;i<c.glyphs.size();++i) {
        const auto &q=c.glyphs[i];
        for(unsigned ty=unsigned(q.y)/16;ty<=unsigned(q.y+13)/16;++ty)
            for(unsigned tx=unsigned(q.x)/16;tx<=unsigned((right24(q)-1)/(16*24));++tx)
                next[cursors[ty*columns+tx]++]=i;
    }
    next[1] = unsigned(next.size());
    for (unsigned i=0;i<c.glyphs.size();++i) {
        next.push_back(unsigned(origin24(c.glyphs[i]))); next.push_back(unsigned(c.glyphs[i].y)*24); next.push_back(indices[i]);
    }
    next[2] = unsigned(next.size());
    for (const auto *g : atlas) append_glyph_words(next,*g);
    // Worst case: 540 unique 96px tiles plus bounded tile lists/quad metadata.
    if(next.size()>700000) return false;
    direct_high=high && direct_high_coverage(c,atlas,indices,next,tiles);
    out = std::move(next); return true;
}
// Rectangles share the glyph upload and require no retained image or texture.
inline unsigned append_chrome(std::span<const ColorRect> rects, unsigned height,
                              std::vector<std::uint32_t> &words) {
    if (rects.empty()) return 0;
    const auto offset=unsigned(words.size());
    const unsigned bands=(height+15)/16;
    words.resize(offset+bands*2);
    // Small lists in paint order, topmost first. Quantize only the lookup.
    for (unsigned band=0;band<bands;++band) {
        const auto start=unsigned(words.size());
        for (auto r=rects.rbegin();r!=rects.rend();++r)
            if (r->y0 < (band+1)*16 && r->y1 > band*16)
                words.insert(words.end(),{r->x0|(r->y0<<16),r->x1|(r->y1<<16),r->rgba});
        words[offset+2*band]=start;
        words[offset+2*band+1]=unsigned(words.size());
    }
    return offset;
}
// Shader ABI: [columns, record offset, mode, opacity], followed by pairs
// [reference offset, count] for 16x16 logical-pixel bins and ordered refs.
// Each 7-word record contains signed origin, texel size, color, resident
// atlas offset and packed ink bounds. No glyph bytes belong to this stream.
template<class Resolve>
bool make_ink_stream(const Canvas &c,Resolve resolve,std::vector<std::uint32_t> &out) {
    if(!c.ink || !valid(c))return false;
    const unsigned columns=(c.width+15)/16,rows=(c.height+15)/16,tiles=columns*rows;
    const auto &glyphs=c.ink->glyphs;
    // Count references first so every bin can write directly into its final
    // GPU upload range. Glyphs remain ordered within each bin.
    struct Bounds {
        unsigned x0{},y0{},x1{},y1{};
    };
    const auto bins_for=[&](const InkGlyph &g) {
        const int x0=std::max(0,g.x+int(g.x0)*g.cell_x);
        const int y0=std::max(0,g.y+int(g.y0)*g.cell_y);
        const int x1=std::min(int(c.width)*1536,g.x+int(g.x1)*g.cell_x);
        const int y1=std::min(int(c.height)*1536,g.y+int(g.y1)*g.cell_y);
        if(x0>=x1 || y0>=y1)return Bounds{};
        constexpr int bin=16*1536;
        return Bounds{unsigned(x0/bin),unsigned(y0/bin),unsigned((x1-1)/bin+1),unsigned((y1-1)/bin+1)};
    };
    const auto for_bins=[&](Bounds b,auto visit) {
        for(unsigned y=b.y0;y<b.y1;++y)
            for(unsigned x=b.x0;x<b.x1;++x)visit(4+2*(y*columns+x));
    };
    std::vector<Bounds> bounds;
    bounds.reserve(glyphs.size());
    std::vector<unsigned> next(4+2*tiles);
    for(const auto &glyph:glyphs) {
        bounds.push_back(bins_for(glyph));
        for_bins(bounds.back(),[&](unsigned slot){++next[slot+1];});
    }
    unsigned records=unsigned(next.size());
    for(unsigned i=0;i<tiles;++i) {
        const unsigned slot=4+2*i;
        next[slot]=records;
        records+=next[slot+1];
        next[slot+1]=0;
    }
    next.resize(records+7*glyphs.size());
    next[0]=columns;next[1]=records;next[2]=unsigned(c.ink->mode);next[3]=c.ink_opacity;
    std::unordered_map<const HighGlyph *,unsigned> resolved;
    for(unsigned i=0;i<glyphs.size();++i) {
        const auto &g=glyphs[i];
        auto [entry,inserted]=resolved.try_emplace(g.tile.get());
        if(inserted && !resolve(g.tile,entry->second))return false;
        for_bins(bounds[i],[&](unsigned slot){
            const unsigned index=next[slot]+next[slot+1];
            next[index]=i;
            ++next[slot+1];
        });
        const std::array record{unsigned(g.x),unsigned(g.y),unsigned(g.cell_x)|(unsigned(g.cell_y)<<16),
            c.ink->mode==OutlineMode::area?g.rgba:c.ink_rgb|0x80000000u,entry->second,
            g.x0|(g.y0<<8)|(g.x1<<16)|(g.y1<<24),0u};
        std::copy(record.begin(),record.end(),next.begin()+records+7*i);
    }
    out=std::move(next);return true;
}
// Shared source-bound PC label painter. Geometry is in logical source units;
// four samples per logical pixel is ink density, not a render-percent override.
enum class LabelRole { menu_item, setting_value, actor_name, inventory_translation, speaker_name };
struct LabelStyle { int cell, baseline; bool centered; };
inline constexpr int speaker_box_width=116;
inline constexpr unsigned label_glyph_limit(LabelRole role) {
    if(role==LabelRole::speaker_name)return 24u;
    return role==LabelRole::inventory_translation?48u:21u;
}
inline constexpr LabelStyle label_style(LabelRole role) {
    switch (role) {
    case LabelRole::menu_item: return {18,14,false};
    case LabelRole::inventory_translation: return {18,14,false};
    case LabelRole::setting_value: return {16,13,true};
    case LabelRole::actor_name: return {18,14,false};
    case LabelRole::speaker_name: return {24,0,true}; // authored tile top, not a UI baseline
    }
    return {};
}
struct LabelGlyph {
    std::shared_ptr<const HighGlyph> tile;
    HighInkBounds ink;
    int advance{}, baseline{}; // in 96px font units
};
using LabelRaster = bool (*)(char32_t, LabelGlyph &);
inline constexpr int label_font_units=96, label_raster_density=4;
struct LabelLayout {
    struct Placed { LabelGlyph glyph; int x{},y{}; };
    std::array<Placed,label_glyph_limit(LabelRole::inventory_translation)> glyphs{};
    ui_coordinates::source::Rect bounds{};
    unsigned count{};
    int cell{};
};

// CPU oracle for the native source blend material's signed /128 rule.
inline std::uint32_t blend(std::uint32_t source, std::uint32_t destination) {
    const int a = int(source >> 24);
    if (!a) return destination;
    std::uint32_t out = source & 0xff000000u;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const int s = int(source >> shift & 255), d = int(destination >> shift & 255);
        const int delta = (s - d) * a;
        const int floor = delta >= 0 ? delta / 128 : -((-delta + 127) / 128);
        out |= std::uint32_t(std::clamp(d + floor, 0, 255)) << shift;
    }
    return out;
}
}


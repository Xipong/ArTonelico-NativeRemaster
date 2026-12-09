#pragma once
// Owned native UI assets and geometry. Source replacements carry explicit
// paint bounds, depth and opacity; the renderer never replays source commands.
#include "at1_ui_coordinates.hpp"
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
// Immutable coverage at the ordinary four-sample text density. Placement,
// colour and authored opacity belong to a draw, not to these retained bytes.
// Keep the unrounded numerator: fading an already rounded RGBA image changes
// thin strokes and the winner of overlapping, differently coloured glyphs.
enum class InkMode : unsigned { label=0, outlined_label=1, placed=2 };
struct Ink {
    unsigned width{},height{};
    InkMode mode{};
    std::vector<std::uint32_t> samples;
};
struct InkLayer {
    std::shared_ptr<const Ink> ink;
    int x{},y{}; // integer logical origin; the mask owns its fractional phase
    std::uint32_t rgba{};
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
struct CaptionRaster {
    explicit CaptionRaster(std::vector<std::uint32_t> source) : pixels(std::move(source)) {
        for(auto pixel:pixels)max_alpha=std::max(max_alpha,pixel>>24);
    }
    std::vector<std::uint32_t> pixels;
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
    std::vector<InkLayer> ink_layers{};
    std::shared_ptr<const InkGeometry> ink{};
    unsigned ink_opacity=128;
    std::uint32_t ink_rgb{};
    // Ordered, untextured chrome behind the glyphs. Both share the canvas fade.
    std::vector<ColorRect> chrome{};
    VisualOwner visual_owner{};
    std::shared_ptr<const CaptionRaster> caption{};
    std::uint32_t tint=neutral_tint;

    const std::vector<std::uint32_t> &pixels() const { return caption ? caption->pixels : rgba; }
    void retain_caption() {
        if(!rgba.empty())caption=std::make_shared<const CaptionRaster>(std::exchange(rgba,{}));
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
    if (!c.rgba.empty() || !c.ink_layers.empty() || c.ink || c.glyph_opacity > 128 || c.glyphs.size() > 540) return false;
    if (c.chrome.size() > 40 || (!c.chrome.empty() && bool(c.source_paint))) return false;
    for (const auto &r : c.chrome)
        if (r.x0 >= r.x1 || r.y0 >= r.y1 || r.x1 > c.width || r.y1 > c.height || (r.rgba >> 24) > 128)
            return false;
    for (const auto &q : c.glyphs)
        if (bool(q.glyph.high) != high_glyphs(c) || !valid_quad(q,c.width,c.height)) return false;
    return true;
}
inline bool valid_outline(const Canvas &c) {
    if(!c.ink || !c.ink_layers.empty() || c.ink_rgb>0xffffffu || !c.rgba.empty() || !c.glyphs.empty() || c.glyph_mode ||
       c.source_paint || c.raster_scale!=4 ||
       c.ink_opacity>128 || c.ink->glyphs.empty() || c.ink->glyphs.size()>540 ||
       unsigned(c.ink->mode)>unsigned(OutlineMode::speaker))return false;
    for(const auto &g:c.ink->glyphs)
        if(!g.tile || g.cell_x<1 || g.cell_x>(c.ink->mode==OutlineMode::area?512:1536) || g.cell_y<1 || g.cell_y>(c.ink->mode==OutlineMode::area?512:1536) ||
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
inline constexpr unsigned max_ink_layers = 540;
inline bool valid_ink(const Canvas &c) {
    if(c.ink || c.glyph_mode || !c.glyphs.empty() || !c.rgba.empty() || c.raster_scale!=4 || c.ink_layers.size()>max_ink_layers)
        return false;
    for(const auto &layer:c.ink_layers) {
        const auto &ink=layer.ink;
        if(!ink || !ink->width || !ink->height || ink->width>max_canvas_width || ink->height>max_canvas_height ||
           unsigned(ink->mode)>unsigned(InkMode::placed) ||
           ink->samples.size()!=std::size_t(ink->width)*ink->height*16 ||
           layer.x < -4096 || layer.x > 4096 || layer.y < -4096 || layer.y > 4096 || (layer.rgba>>24)>128)
            return false;
    }
    return true;
}
inline bool valid(const Canvas &c) {
    const bool placement=!c.wide_origin || (c.width<=max_canvas_width && c.height<=max_canvas_height &&
        (*c.wide_origin)[0]>=-int(max_canvas_width) && (*c.wide_origin)[1]>=0 &&
        (*c.wide_origin)[0]<=2*int(max_canvas_width)-int(c.width) &&
        (*c.wide_origin)[1]<=int(max_canvas_height)-int(c.height));
    if(c.caption && (!c.rgba.empty() || !c.glyphs.empty() || c.glyph_mode || !c.ink_layers.empty() || c.ink ||
        (c.tint>>24)>128))return false;
    if(!c.caption && c.tint!=neutral_tint)return false;
    return placement && (c.glyph_mode || c.chrome.empty()) && valid_source_paint(c) && (c.raster_scale == 1 || c.raster_scale == 2 || c.raster_scale == 4) &&
        c.width && c.width <= max_canvas_width && c.height && c.height <= max_canvas_height &&
        c.x >= 0 && c.y >= 0 && c.x <= 2048 - int(c.width) && c.y <= 2048 - int(c.height) &&
        (c.ink ? valid_outline(c) : c.glyph_mode ? valid_glyphs(c) : !c.ink_layers.empty() ? valid_ink(c) :
            (c.glyphs.empty() && c.pixels().size() == std::size_t(c.width) * c.height * c.raster_scale * c.raster_scale));
}
// Native UI writes color only. Its target names one allocated image, its
// logical extent, the inclusive clipping rectangle and the alpha write policy.
struct CanvasTarget {
    std::uint64_t color_resource{};
    unsigned width{},height{},left{},top{},right{},bottom{};
    bool preserve_alpha{};

    bool intersects(const Canvas &c) const {
        return unsigned(c.x)<=right && unsigned(c.y)<=bottom &&
            unsigned(c.x)+c.width>left && unsigned(c.y)+c.height>top &&
            left<=right && top<=bottom;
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

// CPU definition of the shader's integer ink resolution. This is also the
// reference for the existing canvas/font tests; no layout or font lookup occurs.
inline std::uint32_t ink_color(InkMode mode,std::uint32_t sample,std::uint32_t rgba) {
    const auto opacity=rgba>>24;
    if(!opacity || !sample)return 0;
    auto rgb=rgba&0xffffffu;
    unsigned alpha{};
    if(mode==InkMode::label)alpha=(sample*opacity+7)/15;
    else if(mode==InkMode::placed) {
        constexpr unsigned area=384*384,denominator=15*area;
        alpha=(sample*opacity+denominator/2)/denominator;
    } else {
        const auto bound=sample>>8,fill=sample&255u;
        if(!bound)return 0;
        rgb=0;
        for(unsigned shift=0;shift<24;shift+=8)
            rgb|=(((rgba>>shift&255u)*fill+255*(bound-fill)+bound/2)/bound)<<shift;
        alpha=(bound*opacity+64)/128;
    }
    return alpha ? rgb|(alpha<<24) : 0;
}
inline std::uint32_t ink_pixel(const Canvas &c,unsigned x,unsigned y) {
    std::uint32_t pixel{};
    for(const auto &layer:c.ink_layers) {
        const auto sx=int(x)+(c.x-layer.x)*4,sy=int(y)+(c.y-layer.y)*4;
        if(sx<0 || sy<0 || sx>=int(layer.ink->width)*4 || sy>=int(layer.ink->height)*4)continue;
        const auto color=ink_color(layer.ink->mode,layer.ink->samples[sy*layer.ink->width*4+sx],layer.rgba);
        if((color>>24) && (color>>24)>=(pixel>>24))pixel=color;
    }
    return pixel;
}
// Tile coverage and placement belong to a draw. Keep the unique mask owners
// separately so only their offsets in the bound GPU atlas enter the stream.
struct InkStream {
    std::vector<std::uint32_t> words;
    std::vector<std::shared_ptr<const Ink>> payloads;
};
inline bool make_ink_stream(const Canvas &c,InkStream &out) {
    if(c.ink_layers.empty() || !valid(c))return false;
    const unsigned columns=(c.width+15)/16,rows=(c.height+15)/16,tiles=columns*rows;
    std::vector<unsigned> counts(tiles),cursors(tiles);
    const auto visit=[&](const InkLayer &layer,auto fn) {
        if(!(layer.rgba>>24))return;
        const int left=std::max(0,layer.x-c.x),top=std::max(0,layer.y-c.y);
        const int right=std::min(int(c.width),layer.x-c.x+int(layer.ink->width));
        const int bottom=std::min(int(c.height),layer.y-c.y+int(layer.ink->height));
        if(left>=right || top>=bottom)return;
        for(unsigned y=unsigned(top)/16;y<=unsigned(bottom-1)/16;++y)
            for(unsigned x=unsigned(left)/16;x<=unsigned(right-1)/16;++x)fn(y*columns+x);
    };
    for(const auto &layer:c.ink_layers)visit(layer,[&](unsigned t){++counts[t];});
    unsigned size=4+tiles*2;
    for(auto count:counts)size+=count;
    InkStream next;
    next.words.resize(size);
    next.words[0]=columns;next.words[1]=size;
    unsigned offset=4+tiles*2;
    for(unsigned t=0;t<tiles;++t) {
        next.words[4+t*2]=offset;next.words[5+t*2]=counts[t];
        cursors[t]=offset;offset+=counts[t];
    }
    for(unsigned i=0;i<c.ink_layers.size();++i)
        visit(c.ink_layers[i],[&](unsigned t){next.words[cursors[t]++]=i;});
    next.words.resize(size+c.ink_layers.size()*8);
    for(unsigned i=0;i<c.ink_layers.size();++i) {
        const auto &layer=c.ink_layers[i];
        const auto found=std::find(next.payloads.begin(),next.payloads.end(),layer.ink);
        const auto payload=static_cast<unsigned>(found-next.payloads.begin());
        if(found==next.payloads.end())next.payloads.push_back(layer.ink);
        auto *p=next.words.data()+size+i*8;
        p[0]=std::uint32_t((layer.x-c.x)*4);p[1]=std::uint32_t((layer.y-c.y)*4);
        p[2]=layer.ink->width*4;p[3]=layer.ink->height*4;p[4]=payload;
        p[5]=unsigned(layer.ink->mode);p[6]=layer.rgba;
    }
    out=std::move(next);return true;
}
// Native draw stream: each fixed-size record owns a logical pixel index followed
// by all density*density source texels for that pixel, in local row-major order.
// Entirely transparent logical pixels need no record: source-over preserves all
// destination bytes there, even when the source has nonzero hidden RGB.
struct PixelStream {
    std::vector<std::uint32_t> words;
    std::uint32_t count = 0;
};
// Select a strictly smaller stream before asking the sink for storage. A
// nonempty result can be written directly into the submit arena, without a
// second allocation/copy. nullopt selects dense; zero means no source ink.
template<class Prepare, class Append>
inline std::optional<std::uint32_t> encode_pixel_stream(const Canvas &c, Prepare prepare, Append append) {
    if (!valid(c) || c.glyph_mode || c.ink || !c.ink_layers.empty()) return std::nullopt;
    const auto density = c.raster_scale, stride = c.width * density;
    const auto &pixels=c.pixels();
    const auto record_words = 1u + density * density;
    // Bounded scratch occupancy avoids a second scan of the dense RGBA image.
    // At maximum canvas extent this is 35,840 stack bytes, independent of
    // raster density; the second pass touches only retained source blocks.
    std::array<std::uint64_t, (max_canvas_width * max_canvas_height + 63) / 64> occupied{};
    std::uint32_t count = 0;
    for (unsigned y = 0; y < c.height; ++y) for (unsigned x = 0; x < c.width; ++x) {
        bool visible = false;
        for (unsigned sy = 0; sy < density; ++sy) for (unsigned sx = 0; sx < density; ++sx) {
            const auto alpha = (pixels[(y * density + sy) * stride + x * density + sx] >> 24)*(c.tint>>24)/128;
            if (alpha > 128) return std::nullopt;
            visible |= alpha != 0;
        }
        if (visible) {
            const auto pixel = y * c.width + x;
            occupied[pixel / 64] |= std::uint64_t{1} << (pixel % 64);
            ++count;
        }
    }
    if (!count) return 0;
    const auto words = std::size_t(count) * record_words;
    if (words >= pixels.size()) return std::nullopt;
    prepare(words);
    for (unsigned bucket = 0; bucket < (c.width * c.height + 63) / 64; ++bucket) {
        auto bits = occupied[bucket];
        while (bits) {
            const auto pixel = bucket * 64 + std::countr_zero(bits);
            bits &= bits - 1;
            const auto x = pixel % c.width, y = pixel / c.width;
            append(std::span{&pixel, std::size_t{1}});
            for (unsigned sy = 0; sy < density; ++sy) {
                const auto *first = pixels.data() + (y * density + sy) * stride + x * density;
                if(c.tint==neutral_tint)append(std::span{first, density});
                else {
                    std::array<std::uint32_t,4> row;
                    for(unsigned sx=0;sx<density;++sx)row[sx]=tint_pixel(first[sx],c.tint);
                    append(std::span<const std::uint32_t>{row.data(),density});
                }
            }
        }
    }
    return count;
}
// Standalone owned stream; dense selection or allocation failure leaves out
// untouched.
inline bool make_pixel_stream(const Canvas &c, PixelStream &out) {
    PixelStream next;
    const auto count = encode_pixel_stream(c,
        [&](std::size_t words) { next.words.reserve(words); },
        [&](std::span<const std::uint32_t> words) { next.words.insert(next.words.end(), words.begin(), words.end()); });
    if (!count) return false;
    next.count = *count;
    out = std::move(next);
    return true;
}
// Owned glyph-atlas transport. Header: tile columns, quad offset, atlas offset,
// opacity (high mode adds side=96). Each 16x16 logical tile has {reference offset,count}; each quad is
// {x24,y24,glyph index}; positions are fixed24 logical pixels, never rounded
// glyph origins. A deduplicated 24px/96px alpha4 glyph uses 72/1152 words.
// Offsets are relative words, never producer pointers. Build before publication.
// Cheap rejection hint, never an identity or authority: unequal unsampled
// cells still reach the full byte comparison. No cross-frame cached state.
inline std::uint64_t high_glyph_hint(const HighGlyph &g) {
    std::uint64_t h=1469598103934665603ull;
    for(unsigned at=0;at<g.size();at+=64) {
        std::uint64_t word;std::memcpy(&word,g.data()+at,sizeof(word));
        h=(h^word)*1099511628211ull;
    }
    return h;
}
// Storage words are little-endian packed alpha4. The native source glyph
// stream and the window painter both consume these very same words.
inline void append_glyph_words(std::vector<std::uint32_t> &out,const Glyph &glyph) {
    const auto *bytes=glyph.high?glyph.high->data():glyph.alpha4.data();
    const auto size=glyph.high?glyph.high->size():glyph.alpha4.size();
    for(std::size_t i=0;i<size;i+=4)
        out.push_back(unsigned(bytes[i]) | (unsigned(bytes[i+1])<<8) |
                      (unsigned(bytes[i+2])<<16) | (unsigned(bytes[i+3])<<24));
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
inline bool make_glyph_stream(const Canvas &c, std::vector<std::uint32_t> &out) {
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

inline bool direct_high_coverage(const Canvas &c) {
    if(!c.glyph_mode || !high_glyphs(c) || !valid(c)) return false;
    using Bounds = HighInkBounds;
    struct Cached { const HighGlyph *glyph; Bounds ink; };
    std::vector<Cached> cache;
    std::vector<Bounds> boxes;
    cache.reserve(c.glyphs.size());boxes.reserve(c.glyphs.size());
    for(const auto &q:c.glyphs) {
        const auto *glyph=q.glyph.high.get();
        auto it=std::find_if(cache.begin(),cache.end(),[&](const auto &v){return v.glyph==glyph;});
        if(it==cache.end()) {
            const auto ink=high_ink_bounds(*glyph);
            cache.push_back({glyph,ink});it=cache.end()-1;
        }
        const auto &ink=it->ink;
        if(ink.x0>=ink.x1 || ink.y0>=ink.y1) continue;
        Bounds b{int(origin24(q)*2)+ink.x0*7,q.y*48+ink.y0*7,int(origin24(q)*2)+ink.x1*7,q.y*48+ink.y1*7};
        for(const auto &other:boxes)
            if(b.x0<other.x1 && other.x0<b.x1 && b.y0<other.y1 && other.y0<b.y1) return false;
        boxes.push_back(b);
    }
    return true;
}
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


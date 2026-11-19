#pragma once
// Owned native UI assets and geometry, with optional source-bound compatibility
// retirement words (never guest pointers). Refuse BEFORE committing any work.
#include "at1_ui_coordinates.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace at1::native_ui {
// GIF-consumer callback. Host-side tokens are carried outside guest packets;
// source-bound scratchpad ownership is implemented in at1_native_packets.hpp.
// A successful callback owns raster + exact GS retirement; a refusal MUST NOT
// mutate GS or GPU state. The GIF owner retains tag accounting and Path state.
// Install only before EE/render startup; implementations must synchronize claims
// and invalidation, which may arrive from either execution owner.
namespace packet_consumer {
using Consume = bool (*)(std::uint64_t, std::span<const std::uint8_t, 80>);
using Invalidate = void (*)();
inline std::atomic<Consume> consume{nullptr};
inline std::atomic<Invalidate> invalidate_claims{nullptr};
inline void invalidate() {
    if (const auto fn = invalidate_claims.load()) fn();
}
}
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
struct SpriteTail {
    // Last source span in logical fixed16 coordinates, not a guest address or
    // encoded GS register. The renderer owns compatibility state retirement.
    unsigned x0{}, y0{}, x1{}, y1{}, depth{}, spans{}, opacity{};
};
struct TextureTail {
    // Exact source REGLIST payload, owned values, no guest addresses.
    std::uint64_t tex0{}, rgbaq{}, uv0{}, uv1{}, xyz0{}, xyz1{};
};
struct Canvas {
    int x{}, y{};
    unsigned width{}, height{};
    // Straight RGB; alpha uses the explicit 0..128 UI opacity domain.
    // Row-major dense pixels: (width*raster_scale) x (height*raster_scale).
    std::vector<std::uint32_t> rgba;
    // Geometry remains logical source pixels. Append to preserve old aggregates.
    unsigned raster_scale = 1;
    // Optional native glyph commands. No full-page CPU raster is allocated.
    // Dense caption producers keep the original ABI and leave these empty.
    std::vector<Quad> glyphs{};
    unsigned glyph_opacity = 128;
    bool glyph_mode = false;
    // Source-bound untextured sprite consumers require matching inherited GS
    // blend/depth state; standalone PC-page consumers leave this false.
    bool sprite_state = false;
    SpriteTail sprite_tail{};
    bool textured_state = false;
    TextureTail texture_tail{};
    // Authenticated PC child only: source-bound x'=80+3*x/4.
    bool wide_pc = false;
};
using Submit = bool (*)(const Canvas &);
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
    if (!c.rgba.empty() || c.glyph_opacity > 128 || c.glyphs.size() > 540) return false;
    for (const auto &q : c.glyphs)
        if (bool(q.glyph.high) != high_glyphs(c) || !valid_quad(q,c.width,c.height)) return false;
    return true;
}
inline bool valid_sprite_tail(const Canvas &c) {
    if (!c.sprite_state) return true;
    const auto &t=c.sprite_tail;
    return !c.glyph_mode && t.spans && t.spans<=352 && t.opacity && t.opacity<=128 &&
        t.x0<=t.x1 && t.y0<=t.y1 && t.x1<=2048*16 && t.y1<=2048*16;
}
inline bool valid_texture_tail(const Canvas &c) {
    if (!c.textured_state) return true;
    const auto &t = c.texture_tail;
    const auto alpha = unsigned(t.rgbaq >> 24) & 255u;
    constexpr std::uint64_t uv_mask = 0x3fff3fffull;
    const unsigned x0 = unsigned(t.xyz0) & 65535u, y0 = unsigned(t.xyz0 >> 16) & 65535u;
    const unsigned x1 = unsigned(t.xyz1) & 65535u, y1 = unsigned(t.xyz1 >> 16) & 65535u;
    return !c.sprite_state && !c.glyph_mode && (t.tex0 >> 61) <= 1u && alpha && alpha <= 128 &&
        !(t.uv0 & ~uv_mask) && !(t.uv1 & ~uv_mask) &&
        x0 >= 1728*16 && y0 >= 1824*16 && x0 < x1 && y0 < y1 &&
        x1 <= (1728+2048)*16 && y1 <= (1824+2048)*16 &&
        (t.xyz0 >> 32) == (t.xyz1 >> 32);
}
inline int target_x(const Canvas &c) { return c.wide_pc ? ui_coordinates::source::wide_floor(c.x) : c.x; }
inline unsigned target_width(const Canvas &c) {
    return c.wide_pc ? unsigned(ui_coordinates::source::wide_ceil(c.x + int(c.width)) - target_x(c)) : c.width;
}
inline bool valid(const Canvas &c) {
    return (!c.wide_pc || (c.glyph_mode && !c.sprite_state && !c.textured_state)) &&
        valid_sprite_tail(c) && valid_texture_tail(c) && (c.raster_scale == 1 || c.raster_scale == 2 || c.raster_scale == 4) &&
        c.width && c.width <= 432 && c.height && c.height <= 268 &&
        c.x >= 0 && c.y >= 0 && c.x <= 2048 - int(c.width) && c.y <= 2048 - int(c.height) &&
        (c.glyph_mode ? valid_glyphs(c) : (c.glyphs.empty() && c.rgba.size() == std::size_t(c.width) * c.height * c.raster_scale * c.raster_scale));
}
// Native draw stream: each fixed-size record owns a logical pixel index followed
// by all density*density source texels for that pixel, in local row-major order.
// Entirely transparent logical pixels need no record: source-over preserves all
// destination bytes there, even when the source has nonzero hidden RGB.
struct PixelStream {
    std::vector<std::uint32_t> words;
    std::uint32_t count = 0;
};
// Use the stream only when it is strictly smaller than the dense canvas. False
// preserves out and selects the ordinary dense path; allocation failure also
// leaves out untouched and is handled before renderer publication by the caller.
inline bool make_pixel_stream(const Canvas &c, PixelStream &out) {
    if (!valid(c) || c.glyph_mode) return false;
    const auto density = c.raster_scale, stride = c.width * density;
    const auto record_words = 1u + density * density;
    // Bounded scratch occupancy avoids a second scan of the dense RGBA image.
    // At maximum canvas extent this is 14,472 stack bytes, independent of
    // raster density; the second pass touches only retained source blocks.
    std::array<std::uint64_t, (432 * 268 + 63) / 64> occupied{};
    std::uint32_t count = 0;
    for (unsigned y = 0; y < c.height; ++y) for (unsigned x = 0; x < c.width; ++x) {
        bool visible = false;
        for (unsigned sy = 0; sy < density; ++sy) for (unsigned sx = 0; sx < density; ++sx) {
            const auto alpha = c.rgba[(y * density + sy) * stride + x * density + sx] >> 24;
            if (alpha > 128) return false;
            visible |= alpha != 0;
        }
        if (visible) {
            const auto pixel = y * c.width + x;
            occupied[pixel / 64] |= std::uint64_t{1} << (pixel % 64);
            ++count;
        }
    }
    if (std::size_t(count) * record_words >= c.rgba.size()) return false;
    PixelStream next;
    next.count = count;
    next.words.reserve(std::size_t(count) * record_words);
    for (unsigned bucket = 0; bucket < (c.width * c.height + 63) / 64; ++bucket) {
        auto bits = occupied[bucket];
        while (bits) {
            const auto pixel = bucket * 64 + std::countr_zero(bits);
            bits &= bits - 1;
            const auto x = pixel % c.width, y = pixel / c.width;
            next.words.push_back(pixel);
            for (unsigned sy = 0; sy < density; ++sy) {
                const auto first = c.rgba.begin() + (y * density + sy) * stride + x * density;
                next.words.insert(next.words.end(), first, first + density);
            }
        }
    }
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
inline bool make_glyph_stream(const Canvas &c, std::vector<std::uint32_t> &out) {
    if (!c.glyph_mode || !valid(c)) return false;
    const unsigned columns = (c.width + 15)/16, rows = (c.height + 15)/16;
    const bool high = high_glyphs(c);
    const unsigned header = high ? 5u : 4u;
    std::vector<const Glyph *> atlas;
    std::vector<unsigned> indices;
    std::vector<std::uint64_t> hints;
    for (const auto &q : c.glyphs) {
        // Repeated catalog letters share immutable storage. Identity avoids
        // even computing the hint. Content equality still owns deduplication.
        auto it = atlas.end();
        if(high) it=std::find_if(atlas.begin(),atlas.end(),[&](const auto *g){return g->high==q.glyph.high;});
        std::uint64_t hint=0;
        if(it==atlas.end()) {
            if(high) hint=high_glyph_hint(*q.glyph.high);
            for(unsigned i=0;i<atlas.size();++i)
                if(high ? (hints[i]==hint && *atlas[i]->high==*q.glyph.high)
                        : atlas[i]->alpha4==q.glyph.alpha4) {it=atlas.begin()+i;break;}
        }
        indices.push_back(unsigned(it-atlas.begin()));
        if (it == atlas.end()) {atlas.push_back(&q.glyph);hints.push_back(hint);}
    }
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
    for (const auto *g : atlas) {
        const auto *bytes = high ? g->high->data() : g->alpha4.data();
        const unsigned size = high ? 96*48 : 24*12;
        for(unsigned i=0;i<size;i+=4)
            next.push_back(unsigned(bytes[i]) | (unsigned(bytes[i+1])<<8) | (unsigned(bytes[i+2])<<16) | (unsigned(bytes[i+3])<<24));
    }
    // Worst case: 540 unique 96px tiles plus bounded tile lists/quad metadata.
    if(next.size()>700000) return false;
    out = std::move(next); return true;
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
// All glyphs/metrics and bounds are checked before publication. Never silently
// clip a missing glyph or overflowing label into a successful native page.
inline bool line(std::u32string_view text, int x, int y, Raster raster, std::vector<Quad> &out) {
    if (!raster || text.size() > 60 || x < 0 || x > 432 || y < 0 || y > 268 - 14) return false;
    std::vector<Quad> next;
    // Keep the pen in 1/24 logical pixels. Rounding every 24px-font advance
    // separately at 14px accumulates a half-pixel error per glyph and makes
    // otherwise fitting PC labels drift into adjacent controls or refuse.
    // Keep each absolute origin exact through alignment and atlas transport;
    // only the renderer quantizes to its sample lattice. Retain the existing
    // minimum one-pixel advance contract.
    int pen = 0;
    for (auto scalar : text) {
        Glyph glyph;
        const int origin = x*24 + pen;
        if (!raster(scalar, glyph) || glyph.advance <= 0 || glyph.advance > 24 || origin > (432 - 14)*24) return false;
        Quad quad{0,y,14,glyph};position24(quad,origin);
        next.push_back(std::move(quad));
        pen += std::max(24, glyph.advance * 14);
    }
    out.insert(out.end(), next.begin(), next.end());
    return true;
}
inline bool paint(std::span<const Quad> quads, unsigned opacity, Canvas &out) {
    if (!valid(out) || out.glyph_mode || opacity > 128 || quads.size() > 540) return false;
    for (const auto &q : quads)
        if (!valid_quad(q,out.width,out.height)) return false;
    std::fill(out.rgba.begin(), out.rgba.end(), 0);
    // CPU oracle samples the selected immutable 24px or 96px source.
    // Source metrics remain logical; raster density never changes anchors.
    const int scale = int(out.raster_scale);
    for (const auto &q : quads) {
        const int side = q.glyph.high ? 96 : 24;
        const auto *tile = q.glyph.high ? q.glyph.high->data() : q.glyph.alpha4.data();
        const auto first=ui_coordinates::source::ceil_div(origin24(q)*scale,24);
        const auto last=ui_coordinates::source::ceil_div(right24(q)*scale,24);
        for (int y=0;y<q.size*scale;++y) for (auto x=first;x<last;++x) {
            const auto sx=(x*24-origin24(q)*scale)*side/(q.size*24*scale);
            const auto sy=y*side/(q.size*scale);
            const auto a=((tile[sy*(side/2)+sx/2]>>((sx&1)*4))&15)*opacity/15;
            auto &pixel=out.rgba[(q.y*scale+y)*(out.width*scale)+x];
            // Match the atlas renderer's max-coverage rule for overlapping ink.
            if (a>(pixel>>24)) pixel=0x00ffffffu|(a<<24);
        }
    }
    return true;
}
// CPU oracle for the compatibility framebuffer bridge's signed /128 rule.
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


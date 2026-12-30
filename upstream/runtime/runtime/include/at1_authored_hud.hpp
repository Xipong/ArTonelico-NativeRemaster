#pragma once

// Source-side, ordered type-0 HUD. This adapter never sees a packet, GS
// address, VRAM snapshot, or scene identity. The source owner chooses the
// immutable atlas cell for each record; the window painter sees only quads.
#include "at1_window_ui.hpp"
#include "at1_hud_layout.hpp"
#include "ps2/gs_types.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>

namespace at1::authored_hud {
namespace coords = ui_coordinates;
using coords::RectD;
using Bytes = std::span<const std::uint8_t>;
constexpr unsigned le16(Bytes b, unsigned i) noexcept {
    return unsigned(b[i]) | (unsigned(b[i+1]) << 8);
}
constexpr std::uint32_t le32(Bytes b, unsigned i) noexcept {
    return le16(b,i) | (std::uint32_t(le16(b,i+2)) << 16);
}
constexpr int s16(Bytes b, unsigned i) noexcept {
    return std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(le16(b,i)));
}

struct TexelRect { unsigned left, top, right, bottom; }; // half-open
struct Atlas {
    unsigned bank{}, width{}, height{};
    // Straight RGBA, with the authored 0..128 alpha domain. Row-major.
    std::vector<std::uint32_t> rgba128;
};
using Image = std::shared_ptr<const Atlas>;

// Supported on-disk subset: one linear TIM2 T8 picture + CSM1 RGBA32 CLUT.
// Keep raw alpha until tint is applied; normalizing first would double-round.
inline Image decode_tim2(unsigned bank, Bytes b) {
    if (b.size()<64 || le32(b,0)!=0x324d4954 || (b[4]!=3 && b[4]!=4) || b[5] || le16(b,6)!=1 ||
        le32(b,20)!=1024 || le16(b,30)!=256 || b[32] || b[33]!=1 || b[34]!=3 || b[35]!=5)
        return {};
    const unsigned header=le16(b,28), w=le16(b,36), h=le16(b,38);
    const auto format=std::uint64_t(le32(b,40)) | (std::uint64_t(le32(b,44))<<32);
    if (!w || !h || w>1024 || h>1024 || header<48 || header%16 ||
        ((format>>20)&63)!=19 || w!=(1u<<((format>>26)&15)) || h!=(1u<<((format>>30)&15)) ||
        ((format>>51)&1023) || le32(b,24)!=w*h ||
        le32(b,16)!=header+w*h+1024 || b.size()!=16u+header+w*h+1024) return {};
    const unsigned first=16+header, count=w*h;
    std::array<std::uint32_t,256> palette{};
    for (unsigned i=0;i<palette.size();++i) {
        const unsigned slot=ps2::gs::index8_position(i);
        palette[i]=le32(b,first+count+slot*4);
        if ((palette[i]>>24)>128) return {};
    }
    auto image=std::make_shared<Atlas>();
    image->bank=bank;image->width=w;image->height=h;
    image->rgba128.resize(count);
    const auto indices=b.subspan(first,count);
    std::transform(indices.begin(),indices.end(),image->rgba128.begin(),
                   [&](std::uint8_t index){return palette[index];});
    return image;
}

struct Slot {
    std::uint32_t record;             // actual authored sprite record, not atlas/texture ID
    TexelRect cell;                   // excludes neighboring cells and any unrelated gutter
};
struct Type0 {
    std::span<const std::uint8_t,48> descriptor;
    std::span<const std::uint8_t,20> sprite;
    Slot owner;
    Image atlas;
};
struct State {
    std::uint32_t inherited_tint=0x80808080;
    std::int32_t alpha_scale=128;
};
struct Sprite {
    RectD bounds; // source UI coordinates, before host anchoring
    TexelRect samples;
    std::uint32_t tint;
};

inline std::optional<Sprite> geometry(const Type0 &row, int x, int y, State state) noexcept {
    const auto d=row.descriptor;
    const auto s=row.sprite;
    const auto &image=row.atlas;
    // Different ordinal/kind, depth/state branches, or a borrowed atlas cell
    // are not the same source operation. Nonzero offset at +10 affects depth.
    if (!image || !row.owner.record || le32(d,0)!=row.owner.record || le16(d,8) || le16(d,10) ||
        le16(d,12) || le16(s,14) || image->bank!=le16(s,0)) return {};
    const auto &cell=row.owner.cell;
    if (cell.left>=cell.right || cell.top>=cell.bottom || cell.right>image->width || cell.bottom>image->height ||
        image->width>1024 || image->height>1024 || std::uint64_t(image->width)*image->height!=image->rgba128.size()) return {};
    const int width=s16(s,10), height=s16(s,12);
    if (width<=0 || height<=0 || s16(s,2)<0 || s16(s,4)<0 || s16(s,6)<0 || s16(s,8)<0) return {};
    const TexelRect uv{le16(s,2),le16(s,4),le16(s,6)+1,le16(s,8)+1};
    // Source type-0 uses +.5 at both edges of the half-open texel rectangle.
    // A point sample on the window lattice has a +.5 sample centre too. For
    // unit axes these phases cancel; other scale/filter/address modes need a
    // different proof, not a UV clamp. Tight private crops need zero gutter.
    if (uv.right!=uv.left+unsigned(width) || uv.bottom!=uv.top+unsigned(height) ||
        uv.left<cell.left || uv.top<cell.top || uv.right>cell.right || uv.bottom>cell.bottom) return {};
    const double left=double(x)+s16(d,4)+s16(s,16), top=double(y)+s16(d,6)+s16(s,18);
    // Do not reinterpret wrapped original coordinate lanes as visible native
    // geometry. Bounds are integral here; the original stores 12.4 pixels.
    constexpr auto last=65535.0/coords::source::gs_units;
    if (left<-coords::source::gs_origin_x || left+width>last-coords::source::gs_origin_x ||
        top<-coords::source::gs_origin_y || top+height>last-coords::source::gs_origin_y) return {};
    const auto raw=le32(d,28);
    const auto scale=std::int64_t(raw>>24)*state.alpha_scale/128;
    if (raw && (scale<0 || scale>128)) return {};
    const auto tint=raw ? ((raw&0xffffffu)|(std::uint32_t(scale)<<24)) : state.inherited_tint;
    if ((tint>>24)>128) return {};
    return Sprite{{left,top,left+width,top+height},uv,tint};
}

// Source operation: nearest, texture RGBA modulation, ordinary source-over
// on an overlay. It does not represent arbitrary depth, alpha tests or blend.
inline std::optional<std::uint32_t> modulate(std::uint32_t texel, std::uint32_t tint) noexcept {
    if ((texel>>24)>128 || (tint>>24)>128) return {};
    auto a=(texel>>24)*(tint>>24)/128;
    std::uint32_t rgba=((a*255+64)/128)<<24;
    for (const unsigned shift:{0u,8u,16u})
        rgba|=std::min(255u, ((texel>>shift)&255u)*((tint>>shift)&255u)/128)<<shift;
    return rgba;
}

inline bool canvas(std::span<const Type0> rows, int x, int y, State state, const coords::CanvasSpace &space,
                   std::uint64_t frame, std::uint64_t epoch, window_ui::Canvas &out,
                   ui_layout::Placement placement) noexcept {
    if (rows.empty() || rows.size()>256 || !frame || !epoch || !coords::valid(space)) return false;
    const auto transform=hud_layout::resolve(space,placement);
    if (!transform.valid()) return false;
    try {
        window_ui::Canvas next;
        next.space=space;next.frame=frame;next.owner_epoch=epoch;next.layer=window_ui::Layer::hud;
        next.images.reserve(rows.size());
        std::uint64_t pixels=0;
        for (const auto &row:rows) {
            const auto draw=geometry(row,x,y,state);
            if (!draw) return false;
            const auto full=transform.to_canvas(draw->bounds);
            if (!window_ui::valid_hud_bounds(space,full)) return false;
            const auto uv=draw->samples;
            window_ui::ImageQuad q;
            q.bounds=full;q.width=uv.right-uv.left;q.height=uv.bottom-uv.top;
            pixels+=std::uint64_t(q.width)*q.height;
            if (pixels>4u*1024u*1024u) return false;
            q.pixels.reserve(std::size_t(q.width)*q.height);
            for (unsigned v=uv.top;v<uv.bottom;++v) for (unsigned u=uv.left;u<uv.right;++u) {
                const auto pixel=modulate(row.atlas->rgba128[v*row.atlas->width+u],draw->tint);
                if (!pixel) return false;
                q.pixels.push_back(*pixel);
            }
            // Validate/copy every owned source texel, even when an edit places
            // the whole sprite offscreen. Successful native retirement then
            // remains independent of visibility and never revives old GS art.
            q.source_uv=RectD{0,0,double(q.width),double(q.height)};
            q.sampling=window_ui::ImageSampling::nearest;
            q.hud_anchor=placement.anchor;
            q.aperture_clip=true;
            next.images.push_back(std::move(q));
        }
        if (!window_ui::valid(next)) return false;
        out=std::move(next);
        return true;
    } catch(const std::bad_alloc &) {return false;}
}
} // namespace at1::authored_hud

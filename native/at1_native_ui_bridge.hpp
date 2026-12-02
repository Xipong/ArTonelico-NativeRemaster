#pragma once
#include "render/renderer.hpp"
#include "at1_native_ui.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_battle_materials.hpp"

namespace ps2::renderer::gpu::native_ui_bridge {
struct Target {
    std::uint64_t color_resource{}, depth_resource{};
    std::uint32_t width{}, height{}, left{}, top{}, right{}, bottom{};
    std::uint32_t psm = PSMCT32;
};
struct WriteRect {
    unsigned left, top, right, bottom; // inclusive, as in GS SCISSOR
    explicit operator bool() const { return left<=right && top<=bottom; }
};
// The canonical shader applies this scissor before sampling ink or touching
// the native surface, independently of the source pixel encoding. Use after admit.
inline WriteRect write_rect(const Target &target, const at1::native_ui::Canvas &canvas) {
    const auto x=unsigned(at1::native_ui::target_x(canvas)), y=unsigned(canvas.y);
    return {std::max(x,target.left),std::max(y,target.top),
            std::min(x+at1::native_ui::target_width(canvas)-1,target.right),
            std::min(y+canvas.height-1,target.bottom)};
}

// Hardware adaptation stays here. The source's standalone PC UI owns white
// source-over ink and no depth write, not the previous primitive's texture,
// alpha-test, Z or blend state. Unknown target storage/masks/offsets refuse.
inline bool admit(const State &state, const at1::native_ui::Canvas &canvas, Target &out, const char **reason = nullptr) {
    if (reason) *reason = nullptr;
    const auto refuse = [&](const char *why) { if (reason) *reason = why; return false; };
    if (!at1::native_ui::valid(canvas)) return refuse("invalid-canvas");
    if (state.scanmsk) return refuse("scanline-mask");
    // Original 131c2c packet explicitly writes PRIM=0x156 (CTXT=0), pinned
    // by the UI producer. Never select a target from the previous draw's PRIM.
    const auto &c = state.ctx[0];
    if ((canvas.source_paint) && ((c.alpha & 255u) != 0x44u || state.pabe || c.fba ||
        (c.test & 0x4000u) || ((c.test & 1u) && ((c.test >> 1) & 7u) != 1u) ||
        !(c.zbuf & (1ull << 32)) ||
        ((c.test & (1u << 16)) && ((c.test >> 17) & 3u) != 1u))) return refuse("source-blend-depth-state");

    const auto psm = std::uint32_t(c.frame >> 24) & 63;
    if (psm != PSMCT32 && psm != PSMCT24) return refuse("framebuffer-format");
    if (c.frame >> 32) return refuse("framebuffer-write-mask");
    if ((c.xyoffset & 0xffff) != 1728 * 16 || (c.xyoffset >> 32 & 0xffff) != 1824 * 16) return refuse("coordinate-origin");
    const auto x = at1::native_ui::target_x(canvas);
    const auto width = at1::native_ui::target_width(canvas);
    if (!c.native_color || !c.native_width || !c.native_height) return refuse("missing-native-surface");
    // Source sprites can cross the viewport when the battle list moves.
    // Keep the full ink geometry and clip its writes in the target scissor.
    const bool clip=canvas.source_paint && canvas.source_paint->clip_to_surface;
    if (!clip && (x + width > c.native_width || canvas.y + canvas.height > c.native_height))
        return refuse("surface-bounds");
    Target next{c.native_color,c.native_depth,c.native_width,c.native_height,
        std::uint32_t(c.scissor) & 2047, std::uint32_t(c.scissor >> 32) & 2047,
        std::uint32_t(c.scissor >> 16) & 2047, std::uint32_t(c.scissor >> 48) & 2047, psm};
    if (next.left > next.right || next.top > next.bottom) return refuse("empty-scissor");
    next.right=std::min(next.right,c.native_width-1);
    next.bottom=std::min(next.bottom,c.native_height-1);
    for (auto pixel : canvas.rgba) if ((pixel >> 24) > 128) return refuse("opacity-domain");
    out = next; return true;
}
}

namespace ps2::renderer::gpu::battle_numbers_bridge {
// Validate the owned source contract, never reconstructed GS primitives. No
// pointer reaches guest memory and all arithmetic is bounded before Row's
// layout helpers or glyph accessors are used.
inline bool valid(const at1::battle_numbers::Draw &draw) {
    namespace n=at1::battle_numbers;
    const auto &row=draw.row;
    const auto field=[](const n::Field &f) {
        return n::valid(f) && f.step==16 && !(f.x&15) && !(f.y&15) &&
            std::all_of(f.number.chars.begin(),f.number.chars.begin()+f.number.size,
                        [](char c){return c>='0' && c<='9';});
    };
    if (!draw.frame || !draw.epoch || !field(row.current) ||
        (row.kind!=n::Kind::stats && row.kind!=n::Kind::burst)) return false;
    const auto &atlas=draw.texture;
    if (atlas.tex0!=draw.runs[0].tex0 || atlas.surface ||
        atlas.image!=scene_source::ImageSource{n::texture_descriptor,0,0} ||
        atlas.palette.image.object!=n::texture_descriptor || atlas.palette.image.part!=1 ||
        atlas.palette.first || atlas.palette.count!=256 ||
        atlas.palette.order!=scene_source::PaletteSource::Order::index8) return false;
    const bool burst=row.kind==n::Kind::burst;
    const bool dock=draw.wide && draw.party.invocation &&
        draw.party.frame==draw.frame && draw.party.epoch==draw.epoch &&
        row.placement.frame==draw.frame && row.placement.epoch==draw.epoch;
    if (burst ? (!n::percentage(row.current,dock ? row.placement : n::PercentAnchor{}) ||
        row.maximum.number.size || draw.run_count!=2) :
        (!field(row.maximum) || !n::pair(row.current,row.maximum) || draw.run_count!=3)) return false;
    const auto tex0=draw.runs[0].tex0;
    const auto psm=unsigned(tex0>>20)&63u;
    const auto color=std::uint32_t(draw.runs[0].rgbaq), alpha=color>>24;
    if ((psm!=PSMT8 && psm!=PSMT8H) || ((tex0>>26)&15u)!=8 || ((tex0>>30)&15u)!=7 ||
        ((tex0>>34)&7u)!=1 || ((tex0>>51)&1023u) || (tex0>>61)>1 || !alpha || alpha>128) return false;
    // The original type20 writer sign-extends its 32-bit alpha/RGB result:
    // alpha128 retains FFFFFFFF in RGBAQ's upper half; fades retain zero.
    const auto numeric_rgbaq=std::uint64_t(std::int64_t(std::int32_t(color)));
    unsigned position=0;
    for (unsigned i=0; i<draw.run_count; ++i) {
        const auto &run=draw.runs[i];
        const bool numeric=burst ? i==1 : i!=1;
        const auto count=numeric ? (i==2 ? row.maximum.number.size : row.current.number.size) : 1u;
        if (run.numeric!=numeric || run.count!=count || run.tex0!=tex0 ||
            std::uint32_t(run.rgbaq)!=color || (numeric && run.rgbaq!=numeric_rgbaq)) return false;
        for (unsigned j=0; j<count; ++j,++position) {
            const auto at=row.storage_position(position);
            const auto g=n::glyph(row.kind,row.scalar(at));
            const auto &s=run.sprites[j];
            const auto uv=[](unsigned u,unsigned v) {return std::uint64_t(u*16+8)|(std::uint64_t(v*16+8)<<16);};
            const auto xyz=[](int x,int y) {return std::uint64_t(unsigned(x+1728*16))|
                (std::uint64_t(unsigned(y+1824*16))<<16);};
            if (s.uv0!=uv(g.u,g.v) || s.uv1!=uv(g.u+g.width,g.v+g.height) ||
                s.xyz0!=xyz(row.x(at),row.current.y) ||
                s.xyz1!=xyz(row.x(at)+int(g.width*16),row.current.y+int(g.height*16))) return false;
        }
    }
    return position==row.glyphs();
}
// The first numeric packet establishes ALPHA before HP/MP. Burst's percent
// sign precedes that write, so its inherited source-over formula must match.
inline bool state(const State &s,const at1::battle_numbers::Draw &draw) {
    const auto &c=s.ctx[0];
    return !s.dthe && s.colclamp==1 && !s.pabe && !c.clamp && !(c.tex1&0x1fcu) &&
        ((c.frame>>24)&63u)==PSMCT24 &&
        (draw.row.kind!=at1::battle_numbers::Kind::burst || (c.alpha&255u)==0x44u);
}
}

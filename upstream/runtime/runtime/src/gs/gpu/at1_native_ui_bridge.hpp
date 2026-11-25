#pragma once
#include "../gs.hpp"
#include "at1_native_ui.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_battle_materials.hpp"

namespace ps2::gs::gpu::native_ui_bridge {
struct Target {
    std::uint32_t bp{}, bw{}, left{}, top{}, right{}, bottom{};
    std::uint32_t psm = PSMCT32;
};
struct WriteRect {
    unsigned left, top, right, bottom; // inclusive, as in GS SCISSOR
    explicit operator bool() const { return left<=right && top<=bottom; }
};
// The canonical shader applies this scissor before sampling ink or touching
// VRAM, independently of how the source pixels are encoded. Use after admit.
inline WriteRect write_rect(const Target &target, const at1::native_ui::Canvas &canvas) {
    const auto x=unsigned(at1::native_ui::target_x(canvas)), y=unsigned(canvas.y);
    return {std::max(x,target.left),std::max(y,target.top),
            std::min(x+at1::native_ui::target_width(canvas)-1,target.right),
            std::min(y+canvas.height-1,target.bottom)};
}

template<class Visit> void for_each_write_page_run(const Target &target, WriteRect rect, Visit visit) {
    // Admitted CT24/32 share 64x32 pages and have page-aligned, nonwrapping bases.
    if (!rect) return;
    for (unsigned row=rect.top/32; row<=rect.bottom/32; ++row) {
        const auto base=std::uint64_t(target.bp)*256 + std::uint64_t(row*target.bw)*8192;
        visit(base+std::uint64_t(rect.left/64)*8192,base+std::uint64_t(rect.right/64+1)*8192);
    }
}
// Hardware adaptation stays here. The source's standalone PC UI owns white
// source-over ink and no depth write, not the previous primitive's texture,
// alpha-test, Z or blend state. Unknown target storage/masks/offsets refuse.
inline bool admit(const State &state, const at1::native_ui::Canvas &canvas, Target &out, const char **reason = nullptr) {
    if (reason) *reason = nullptr;
    const auto refuse = [&](const char *why) { if (reason) *reason = why; return false; };
    if (!at1::native_ui::valid(canvas)) return refuse("invalid-canvas");
    if (state.scanmsk) return refuse("scanline-mask");
    if (!(state.prmodecont & 1)) return refuse("prmode-override");
    // Original 131c2c packet explicitly writes PRIM=0x156 (CTXT=0), pinned
    // by the UI producer. Never select a target from the previous draw's PRIM.
    const auto &c = state.ctx[0];
    if ((canvas.sprite_state || canvas.textured_state) && ((c.alpha & 255u) != 0x44u || state.pabe || c.fba ||
        (c.test & 0x4000u) || ((c.test & 1u) && ((c.test >> 1) & 7u) != 1u) ||
        !(c.zbuf & (1ull << 32)) ||
        ((c.test & (1u << 16)) && ((c.test >> 17) & 3u) != 1u))) return refuse("source-blend-depth-state");

    const auto psm = std::uint32_t(c.frame >> 24) & 63;
    if (psm != PSMCT32 && psm != PSMCT24) return refuse("framebuffer-format");
    if (c.frame >> 32) return refuse("framebuffer-write-mask");
    if ((c.xyoffset & 0xffff) != 1728 * 16 || (c.xyoffset >> 32 & 0xffff) != 1824 * 16) return refuse("coordinate-origin");
    const auto x = at1::native_ui::target_x(canvas);
    const auto width = at1::native_ui::target_width(canvas);
    const auto bw = std::uint32_t(c.frame >> 16) & 63;
    if (!bw || x + width > bw * 64) return refuse("framebuffer-pitch");
    Target next{(std::uint32_t(c.frame) & 511) * 32, bw,
        std::uint32_t(c.scissor) & 2047, std::uint32_t(c.scissor >> 32) & 2047,
        std::uint32_t(c.scissor >> 16) & 2047, std::uint32_t(c.scissor >> 48) & 2047, psm};
    // Non-wrapping, non-aliased CT32 pages only. No inference from TBP/name.
    const auto last_page = (canvas.y + canvas.height - 1) / 32 * bw + (x + width - 1) / 64;
    if (next.left > next.right || next.top > next.bottom) return refuse("empty-scissor");
    if (std::uint64_t(next.bp) * 256 + (last_page + 1) * 8192 > kMemorySize) return refuse("framebuffer-wrap");
    // The canvas does not sample the original palette. Its TEX0 write still
    // performs the original CLD=1 load, after the canvas, so the full read
    // footprint must be disjoint from the destination. Match gs.wgsl's
    // clut_read: CSM1 stays within one page in all admitted CPSMs, while
    // CSM2 reads one TEXCLUT row. CSA selects slot entries, not source pages.
    if (canvas.textured_state && (canvas.texture_tail.tex0 >> 61) == 1u) {
        const auto tex0 = canvas.texture_tail.tex0;
        const auto tex_psm = (tex0 >> 20) & 63u;
        const auto cpsm = (tex0 >> 51) & 15u;
        const bool eight = tex_psm == PSMT8 || tex_psm == PSMT8H;
        if ((!eight && tex_psm != PSMT4 && tex_psm != PSMT4HL && tex_psm != PSMT4HH) ||
            (cpsm != PSMCT32 && cpsm != PSMCT16 && cpsm != PSMCT16S))
            return refuse("source-clut-layout");
        const std::uint64_t base = ((tex0 >> 37) & 0x3fffu) * 256;
        std::uint64_t first_page = 0, last_page = 0;
        if (tex0 & (1ull << 55)) {
            const auto cbw = state.texclut & 63u;
            if (!cbw) return refuse("source-clut-layout");
            const auto u = ((state.texclut >> 6) & 63u) * 16;
            const auto v = (state.texclut >> 12) & 1023u;
            const auto row = (v / (cpsm == PSMCT32 ? 32 : 64)) * cbw;
            first_page = row + u / 64;
            last_page = row + (u + (eight ? 255 : 15)) / 64;
        }
        const auto clut_start = base + first_page * 8192;
        const auto clut_end = base + (last_page + 1) * 8192;
        if (clut_end > kMemorySize) return refuse("source-clut-wrap");
        bool aliases=false;
        for_each_write_page_run(next,write_rect(next,canvas),[&](auto first,auto end) {
            aliases |= first<clut_end && clut_start<end;
        });
        if (aliases) return refuse("source-clut-alias");
    }
    for (auto pixel : canvas.rgba) if ((pixel >> 24) > 128) return refuse("opacity-domain");
    out = next; return true;
}
}

namespace ps2::gs::gpu::battle_numbers_bridge {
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
    if (!draw.frame || !draw.epoch || !draw.owner || draw.asset>=draw.owner->assets.size() ||
        !at1::battle_materials::owns(at1::battle_materials::stats,draw.owner->assets[draw.asset]) ||
        !field(row.current) || (row.kind!=n::Kind::stats && row.kind!=n::Kind::burst)) return false;
    const bool burst=row.kind==n::Kind::burst;
    if (burst ? (!n::percentage(row.current) || row.maximum.number.size || draw.run_count!=2) :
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

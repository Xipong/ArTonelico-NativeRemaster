#pragma once
#include "../gs.hpp"
#include "at1_native_ui.hpp"

namespace ps2::gs::gpu::native_ui_bridge {
struct Target {
    std::uint32_t bp{}, bw{}, left{}, top{}, right{}, bottom{};
    std::uint32_t psm = PSMCT32;
};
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
    // Native glyphs do not read the original palette. For CLD=1, the
    // identical TEX0 write can retire after the canvas only when the CT32
    // CSM1 palette footprint is disjoint from every page the canvas writes.
    // The native CLUT loads read 16x16 for T8/T8H and 8x2 for T4/T4HL, all
    // contained in the first CT32 page relative to CBP.
    if (canvas.textured_state && (canvas.texture_tail.tex0 >> 61) == 1u) {
        const auto tex0 = canvas.texture_tail.tex0;
        const auto tex_psm = (tex0 >> 20) & 63u;
        if ((tex_psm != PSMT8 && tex_psm != PSMT8H && tex_psm != PSMT4 && tex_psm != PSMT4HL) || ((tex0 >> 51) & 31u))
            return refuse("source-clut-layout");
        const std::uint64_t clut_start = ((tex0 >> 37) & 0x3fffu) * 256;
        const std::uint64_t clut_end = clut_start + 8192;
        if (clut_end > kMemorySize) return refuse("source-clut-wrap");
        const unsigned left = std::max(unsigned(x),next.left), right = std::min(unsigned(x)+width-1,next.right);
        const unsigned top = std::max(unsigned(canvas.y),next.top), bottom = std::min(unsigned(canvas.y)+canvas.height-1,next.bottom);
        if (left<=right && top<=bottom) for (unsigned row=top/32; row<=bottom/32; ++row) {
            const auto first = std::uint64_t(next.bp)*256 + std::uint64_t(row*bw+left/64)*8192;
            const auto end = first + std::uint64_t(right/64-left/64+1)*8192;
            if (first<clut_end && clut_start<end) return refuse("source-clut-alias");
        }
    }
    for (auto pixel : canvas.rgba) if ((pixel >> 24) > 128) return refuse("opacity-domain");
    out = next; return true;
}
}

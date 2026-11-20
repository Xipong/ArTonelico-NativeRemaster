#pragma once

#include "at1_fmv_frame.hpp"
#include "gs.hpp"

namespace ps2::gs::at1_fmv {

struct WholeDraw {
    State state;
    Vertex vertices[2];
};

// Construction is shared by preflight and the authenticated GIF replay.
inline WholeDraw whole_draw(const State &s, const Vertex *v, Geometry g) {
    WholeDraw out{s,{v[0],v[1]}};
    out.state.ctx[0].tex0 = (s.ctx[0].tex0 & ~(15ull<<26)) | (std::uint64_t(g.scale==2 ? 9 : 10)<<26);
    out.vertices[1].x += width*16-g.strip_dx();
    out.vertices[1].u += (g.decoded_width()-strip_width)*16;
    return out;
}

// Render-side admission AT the first real GS primitive, never from guessed
// TEX1/ALPHA/XYOFFSET or from a host display callback. The shared owned image
// material consumes Frame::pixels (decoded CT32) with an image-edge clamp.
// Caller must preserve movie tagging and admissions/ACK of the source picture.
// No canonical GS register is mutated. Refusal leaves all strips untouched.
inline std::optional<WholeDraw> expand(const Frame &frame, const State &s,
                                      std::span<const Vertex> v) {
    const auto g = geometry(frame.record);
    if (!g.scale || frame.pixels.size() != g.decoded_width()*g.decoded_height() || v.size() != 2 || (s.prim&0x7ffu) != 0x156 ||
        !(s.prmodecont&1u) || (s.scanmsk&3u)) return {};
    const auto &c = s.ctx[0];
    constexpr auto scissor = (std::uint64_t(width-1)<<16) | (std::uint64_t(height-1)<<48);
    const auto psm = (c.frame >> 24) & 63u;
    // Preserve the full original scissor and phase, and allow only ALWAYS/no
    // depth test. The observed opening writes Z16S; the whole sprite must
    // still do those writes, without moving them across an aliasing IMAGE.
    if ((c.scissor & 0x7ff07ff07ff07ffull) != scissor ||
        unsigned(c.xyoffset&0xffffu) != frame.x || unsigned((c.xyoffset>>32)&0xffffu) != frame.y ||
        ((c.frame>>16)&63u) != 10 || psm > 1 ||
        ((c.test & (1ull<<16)) && ((c.test>>17)&3u) > 1) ||
        (c.clamp&0xau) || ((c.tex1>>2)&7u) || ((c.tex1>>6)&7u) > 1) return {};
    // At 2× point samples land within their own strip (phase 1/4 texel).
    // Bilinear can read unwritten strip padding, so reject it even when
    // that would hide a seam: its equivalence needs a separate proof.
    if (g.scale==2 && (c.tex1 & 0x1e0u)) return {};
    const auto layout = (1ull<<14) | (6ull<<26) | (std::uint64_t(g.scale==2 ? 8 : 9)<<30);
    if ((c.tex0 & ((1ull<<34)-1)) != (layout | frame.tbp)) return {};
    // Later guest IMAGE uploads still land in scratch VRAM. No reorder is
    // equivalent if those uploads can hit the active framebuffer.
    constexpr auto page_size = 8192u, rows = height / 32u;
    const auto fb = unsigned(c.frame&511u) * page_size, scratch = frame.tbp * 256u;
    const auto fb_end = fb + 10 * rows * page_size, scratch_end = scratch + (g.decoded_height()/32u) * page_size;
    if (fb_end > kMemorySize || scratch_end > kMemorySize || (fb < scratch_end && scratch < fb_end)) return {};
    const auto zfb = unsigned(c.zbuf & 511u) * page_size;
    const bool zwrite = !(c.zbuf & (1ull<<32));
    const bool depth_palette_profile = frame.record==35 || frame.record==85;
    if (zwrite) {
        if (!depth_palette_profile || ((c.zbuf >> 24) & 15u) != (PSMZ16S & 15u)) return {};
        const auto zend = zfb + 10 * (height / 64u) * page_size;
        if (zend > kMemorySize || (zfb < fb_end && fb < zend) || (zfb < scratch_end && scratch < zend)) return {};
    }
    // Retail AT_OP01 emits CLD=1, CBP=0, CSM1, CPSM32, CSA=0. Replay
    // performs every load. With DRAW and XYOFFSET aligned, that load only
    // reads page 0 within x<16,y<16: if page 0 is the color target, it is
    // already updated by the first stock strip before every subsequent load.
    // CT24 and CT32 use the same physical XY addressing for that block.
    constexpr std::uint64_t opening_clut = 1ull<<61;
    const auto tex_upper = c.tex0 & (~0ull << 37);
    if (tex_upper && (!depth_palette_profile || tex_upper != opening_clut || psm != PSMCT24 ||
                     (fb != 0u && fb != 140u*page_size) || scratch < page_size || (zwrite && !zfb))) return {};
    const auto rgba = [](Vertex a) {
        return std::uint32_t(a.r)|(std::uint32_t(a.g)<<8)|(std::uint32_t(a.b)<<16)|(std::uint32_t(a.a)<<24);
    };
    if (v[0].x != frame.x || v[0].y != frame.y || v[1].x != frame.x+g.strip_dx() ||
        v[1].y != frame.y+height*16 || v[0].u != g.phase() || v[0].v != g.phase() ||
        v[1].u != strip_width*16+g.phase() || v[1].v != g.decoded_height()*16+g.phase() ||
        rgba(v[0]) != frame.rgba || rgba(v[1]) != frame.rgba) return {};
    return whole_draw(s,v.data(),g);
}

}

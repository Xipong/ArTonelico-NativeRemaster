#pragma once
// Independent GS contract oracle shared by the real CPU and optional native WGPU consumers.
// DATE24 reference: PCSX2 GSRendererHW.cpp:3212-3219 / GSRendererSW.cpp:958-965
// (tested on PS2: DATE + 24-bit rejects the draw, independent of DATM).
#include "gs/gs.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace date24 {
using namespace ps2::gs;
constexpr unsigned x = 3, y = 5, fbp = 0, zbp = 32;
constexpr unsigned old_z = 0x1234, new_z = 0x5678;
enum Profile { plain, depth, keep, fb_only, zb_only, rgb_only, masked, zmasked,
               znever, zequal, blend, pabe, forced_alpha, profile_count };
struct Case {
    unsigned psm, date, datm, abit, context, profile;
    State state{};
    Vertex vertex{};
    std::uint32_t before, after, depth_after;
};
inline std::uint32_t pack16(std::uint32_t c) {
    return ((c >> 3) & 31) | (((c >> 11) & 31) << 5) |
           (((c >> 19) & 31) << 10) | ((c >> 16) & 0x8000);
}
inline std::vector<Case> cases() {
    std::vector<Case> out;
    // PCSX2's (FRAME.PSM & 0xF) comparison also covers PSMZ24 as a frame.
    for (unsigned psm : {PSMCT32, PSMCT24, PSMCT16, PSMCT16S, PSMZ24})
    for (unsigned date : {0u, 1u}) for (unsigned datm : {0u, 1u})
    for (unsigned abit : {0u, 1u}) for (unsigned ctx : {0u, 1u})
    for (unsigned p = 0; p < profile_count; ++p) {
        Case c{psm, date, datm, abit, ctx, p};
        const bool sixteen = psm == PSMCT16 || psm == PSMCT16S;
        c.before = 0x00201810 | ((abit ? 0xD5u : 0x55u) << 24);
        if (sixteen) c.before = pack16(c.before);
        c.vertex.x = x * 16; c.vertex.y = y * 16;
        c.vertex.r = 120; c.vertex.g = 80; c.vertex.b = 40;
        c.vertex.a = 96; c.vertex.z = p == zequal ? old_z : new_z;
        auto &s = c.state; s.prim = ctx << 9; s.prmodecont = 1; s.colclamp = 1;
        auto &r = s.ctx[ctx];
        const bool zte = p != plain;
        r.frame = (1ull << 16) | (std::uint64_t(psm) << 24);
        r.zbuf = 1; // separate 8-KiB Z32 base, writes enabled
        r.test = (date << 14) | (datm << 15) | (zte << 16) |
                 ((p == znever ? 0u : p == zequal ? 3u : 1u) << 17);
        r.scissor = (15ull << 16) | (15ull << 48);
        bool fb = true, z = zte, alpha = true;
        if (p >= keep && p <= rgb_only) {
            r.test |= 1u | ((p - keep) << 12); // ATE=1, ATST=NEVER
            fb = p != keep && p != zb_only;
            z = p == zb_only;
            alpha = p != rgb_only;
        }
        if (p == masked) r.frame |= 0x00FF00FFull << 32;
        if (p == zmasked) { r.zbuf |= 1ull << 32; z = false; }
        if (p == znever || p == zequal) { fb = false; z = false; }
        const bool pass = !date || ((psm != PSMCT24 && psm != PSMZ24) && abit == datm);
        if (!pass) { fb = false; z = false; }
        unsigned rr = 120, gg = 80, bb = 40;
        if (p == blend || p == pabe) {
            s.prim |= 0x40; s.pabe = p == pabe;
            r.alpha = (1u << 2) | (1u << 6); // (Cs-Cd)*As/128+Cd
            if (p == blend) {
                const unsigned dst[3] = {16, 24, 32}, src[3] = {rr, gg, bb};
                unsigned rgb[3];
                for (unsigned k = 0; k < 3; ++k)
                    rgb[k] = ((src[k] - dst[k]) * 96u) / 128u + dst[k];
                rr = rgb[0]; gg = rgb[1]; bb = rgb[2];
            }
        }
        if (p == forced_alpha) r.fba = 1;
        unsigned value = rr | (gg << 8) | (bb << 16) |
                         ((p == forced_alpha ? 224u : 96u) << 24);
        unsigned mask = p == masked ? 0x00FF00FFu : 0;
        if (!alpha) mask |= 0xFF000000u;
        if (psm == PSMCT24 || psm == PSMZ24) mask |= 0xFF000000u;
        if (sixteen) { value = pack16(value); mask = pack16(mask); }
        c.after = fb ? (value & ~mask) | (c.before & mask) : c.before;
        c.depth_after = z ? c.vertex.z : old_z;
        out.push_back(c);
    }
    return out;
}
}

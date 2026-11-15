#pragma once
#include <cstdint>
#include <string_view>

namespace ps2::gs::external {
// Physical aspect is independent of the non-square PS2 framebuffer pixels.
inline std::uint32_t aspect(bool widescreen) { return widescreen ? 1u : 0u; }
inline bool absolute_windows_path(std::string_view p) {
    const auto slash = [](char c) { return c == '/' || c == char(92); };
    return (p.size() >= 3 && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
            p[1] == ':' && slash(p[2])) ||
           (p.size() > 4 && slash(p[0]) && slash(p[1]) && !slash(p[2]));
}
struct Progress {
    std::uint32_t prim = 0, vertices = 0;
    std::uint64_t total = 0;
    void reset(bool clear_total) { prim = vertices = 0; if (clear_total) total = 0; }
    void write(std::uint32_t reg, std::uint64_t value) {
        if (reg == 0) { prim = static_cast<std::uint32_t>(value) & 7u; vertices = 0; return; }
        if (reg != 4 && reg != 5 && reg != 12 && reg != 13) return;
        ++vertices;
        const std::uint32_t needed = prim == 0 || prim == 7 ? 1 : prim == 1 || prim == 2 || prim == 6 ? 2 : 3;
        if (vertices < needed) return;
        if (reg == 4 || reg == 5) ++total;
        vertices = prim == 2 ? 1 : prim == 4 || prim == 5 ? 2 : 0;
    }
};
}

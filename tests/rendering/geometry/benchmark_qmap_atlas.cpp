// Build this source against each revision's renderer headers. Timings cover
// publication and all chart queries for each independently decoded atlas.
#include "native_texture_opacity.hpp"
#include <cstdio>
#include <ctime>

namespace hw = ps2::renderer::gpu::hw;
namespace qmap = hw::qmap_alpha_support;

void measure(unsigned side, bool uniform, unsigned chart_count) {
    std::uint64_t digest = 0;
    const auto start = std::clock();
    for (unsigned revision = 0; revision < 5; ++revision) {
        std::vector<std::uint32_t> pixels(side * side, 0x123456u);
        for (unsigned y = 0; y < side; ++y) for (unsigned x = 0; x < side; ++x) {
            const bool interior = x >= side/5 && x < 5*side/6 && y >= side/6 && y < 4*side/5;
            if (uniform || (interior && (x + y + revision) % 3))
                pixels[y * side + x] |= 0x80000000u;
        }
        hw::AtlasOpacity atlas;
        const auto alpha = atlas.analyze(pixels, side, side);
        digest = digest * 31 + alpha.minimum + alpha.maximum;
        for (unsigned i = 0; i < chart_count; ++i) {
            const float u = (i % 16) / 16.f, v = (i / 16) / 16.f;
            const qmap::AddressAxis axis{side, 0, 0, 0};
            const qmap::Chart chart{{u-1, v-1, side-.5f-v, side-.5f-u}, {axis, axis}};
            if (const auto bounds = atlas.support(chart))
                digest = digest * 31 + std::uint64_t(bounds->bounds().area() * 16);
        }
    }
    std::printf("%ux%u uniform=%u charts=%u %.3f ms digest=%016llx\n", side, side,
                unsigned(uniform), chart_count, 1000.0 * (std::clock()-start) / CLOCKS_PER_SEC,
                static_cast<unsigned long long>(digest));
}
int main() {
    // A reused decoding buffer may contain pixels after the declared image.
    // Exercise mixed and uniform revisions on the same material owner.
    hw::AtlasOpacity atlas;
    std::array<std::uint32_t, 5> pixels{0, 0x80000000u, 0, 0, 0xff000000u};
    const auto mixed = atlas.analyze(pixels, 2, 2);
    if (!mixed.known || mixed.minimum != 0 || mixed.maximum != 128) return 1;
    pixels[1] = 0;
    if (atlas.analyze(pixels, 2, 2) != hw::pc_material::AlphaRange::constant(0) ||
        atlas.range(0, 0, 1, 1).known) return 1;
    for (unsigned side : {32u, 128u, 512u}) {
        measure(side, false, 1);
        measure(side, false, 256);
        measure(side, true, 1);
    }
}

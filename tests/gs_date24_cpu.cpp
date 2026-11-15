// Complete production CPU raster and GS VRAM helpers; no game, window or fake pixel API.
#include "gs/raster.cpp"
#include "gs/gs.cpp"
#include "gs_date24_cases.hpp"
#include <iostream>
int main() {
    using namespace date24;
    ps2::gs::build_tables();
    unsigned bad = 0, n = 0;
    for (const auto &c : cases()) {
        std::memset(memory(), 0xA5, kMemorySize);
        const unsigned storage = c.psm == PSMCT24 ? PSMCT32 : c.psm == PSMZ24 ? PSMZ32 : c.psm;
        write_pixel(storage, fbp, 1, x, y, c.before);
        write_pixel(PSMZ32, zbp, 1, x, y, old_z);
        raster::draw(c.state, &c.vertex, 1);
        const auto color = read_pixel(storage, fbp, 1, x, y);
        const auto z = read_pixel(PSMZ32, zbp, 1, x, y);
        if (color != c.after || z != c.depth_after) {
            ++bad;
            std::cout << "mismatch psm=" << c.psm << " DATE=" << c.date
                      << " DATM=" << c.datm << " dstbit=" << c.abit
                      << " context=" << c.context << " profile=" << c.profile
                      << std::hex << " color=" << color << " expected=" << c.after
                      << " z=" << z << " expected_z=" << c.depth_after << std::dec << '\n';
        }
        // Guard adjacent pixels and halfword sharing in the real swizzled VRAM.
        for (unsigned dx : {1u, 2u}) {
            if (read_pixel(PSMCT32, fbp, 1, x + dx, y + 1) != 0xA5A5A5A5u ||
                read_pixel(PSMZ32, zbp, 1, x + dx, y + 1) != 0xA5A5A5A5u) ++bad;
        }
        ++n;
    }
    std::cout << "PRODUCTION_CPU_DATE cases=" << n << " mismatches=" << bad << '\n';
    return bad ? 1 : 0;
}

#include "ps2/mmi.hpp"
#include <cassert>
#include <random>

int main() {
    std::mt19937 rng(12345);
    constexpr int low[]{0, 1, 4, 5}, high[]{2, 3, 6, 7};
    for (int mode = 0; mode < 3; ++mode) for (int n = 0; n < 1000; ++n) {
        ps2::Cpu c{};
        ps2::Reg128 d{}, s{}, t{}, lo{}, hi{};
        for (int i = 0; i < 8; ++i) {
            s.sh[i] = n ? static_cast<std::int16_t>(rng()) : 1;
            t.sh[i] = n ? static_cast<std::int16_t>(rng()) : 1;
        }
        for (int i = 0; i < 4; ++i)
            lo.w[i] = hi.w[i] = n ? rng() : mode == 2 ? 0x80000000u : 0x7fffffffu;
        c.lo = lo; c.hi = hi;
        // A wide signed reference reduced to the guest's 32-bit accumulator.
        const auto expected = [&](std::uint32_t initial, int i) {
            const auto term = std::int64_t(s.sh[i]) * t.sh[i];
            return std::uint32_t(mode == 0 ? term : mode == 1 ? std::int64_t(initial) + term : std::int64_t(initial) - term);
        };
        ps2::mmi::pmulth(c, d, s, t, mode);
        for (int k = 0; k < 4; ++k) {
            assert(c.lo.w[k] == expected(lo.w[k], low[k]));
            assert(c.hi.w[k] == expected(hi.w[k], high[k]));
        }
        assert(d.w[0] == c.lo.w[0] && d.w[1] == c.hi.w[0] &&
               d.w[2] == c.lo.w[2] && d.w[3] == c.hi.w[2]);
    }
}

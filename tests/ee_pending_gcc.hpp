// GCC compilation seam for an unused VU inline in generated.hpp.
// The EE interrupt contract does not execute VU arithmetic.
#if !defined(__clang__)
#include "ps2/cpu.hpp"
inline ps2::s16x8 __builtin_elementwise_min(ps2::s16x8 a, ps2::s16x8 b) {
    ps2::s16x8 out{};
    for (int i = 0; i < 8; ++i) out[i] = a[i] < b[i] ? a[i] : b[i];
    return out;
}
#endif

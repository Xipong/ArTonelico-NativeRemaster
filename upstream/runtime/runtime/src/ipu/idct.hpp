#pragma once

#include <cstdint>

namespace ps2::ipu {

// The 8 x 8 inverse transform of BDEC: 64 dequantised coefficients in (row v, column u), 64 pixels out (row y, column x), each the
// double-precision sum of cos(y, v) * cos(x, u) * coefficient rounded half up and clamped to -256..255.
// `idct` is the fast version (AVX2 selected at runtime on supported x86 CPUs), `idct_plain` the plain C++ one; both give the same pixels bit for bit for
// the decoder coefficient domain (tests/idct_exact.cpp checks that against the old code).
void idct(const int *in, std::int16_t *out);
void idct_plain(const int *in, std::int16_t *out);

// Writes a uniform DC-only intra block when MPEG mismatch control and rounding permit it.
bool idct_intra_dc(int dc, std::int16_t *out);

}  // namespace ps2::ipu


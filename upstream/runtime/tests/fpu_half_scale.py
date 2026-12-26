#!/usr/bin/env python3
"""Check EE division and scaling across all 65536 signed 5:10 input patterns.

Shift the magnitude by 13 bits and the sign by 16, then divide by 2^-112.
Exponent zero flushes to zero. Exponent 31 stays finite in this encoding.
Compare the decoded value and its products against exact binary arithmetic.
"""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
CXX = sys.argv[1] if len(sys.argv) > 1 else "clang++"

SOURCE = r'''
#include "ps2/fpu.hpp"
#include <cmath>
#include <cstdio>

using namespace ps2::fp;

static double as_double(std::uint32_t x) { return std::bit_cast<float>(x); }

int main() {
    int bad = 0, checked = 0;
    const std::uint32_t kScale = 0x07800000u;  // 2^-112
    const float factors[] = {-1.0f, 0.25f, 0.5f, 1.0f, 2.5f, 5.0f};
    for (std::uint32_t h = 0; h < 0x10000u; ++h) {
        std::uint32_t fcr = 0;
        const std::uint32_t bits = ((h & 0x8000u) << 16) | ((h & 0x7FFFu) << 13);
        const std::uint32_t decoded = ee::div(fcr, bits, kScale);
        const unsigned e = (h >> 10) & 31u, m = h & 1023u;
        double want = e ? std::ldexp(1.0 + m / 1024.0, static_cast<int>(e) - 15) : 0.0;
        if (h & 0x8000u) want = -want;
        ++checked;
        if (as_double(decoded) != want || (fcr & 0xFFFFu) != 0) {
            if (bad++ < 10) std::printf("half %04X: got %08X (%g), wanted %g, fcr %08X\n", h, decoded, as_double(decoded), want, fcr);
            continue;
        }
        for (float f : factors) {
            std::uint32_t fc = 0;
            const std::uint32_t scaled = ee::mul(fc, decoded, std::bit_cast<std::uint32_t>(f));
            const double exact = want * f;  // every product here is exact in a float: the half has 11 significant bits
            ++checked;
            if (as_double(scaled) != exact) {
                if (bad++ < 10) std::printf("half %04X x %g: got %08X (%g), wanted %g\n", h, f, scaled, as_double(scaled), exact);
            }
        }
    }
    std::printf("%d checks, %d wrong\n", checked, bad);
    return bad != 0;
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src = pathlib.Path(tmp) / "half.cpp"
        exe = pathlib.Path(tmp) / "half.exe"
        src.write_text(SOURCE)
        build = subprocess.run([CXX, "-std=c++20", "-O1", "-I", str(ROOT / "runtime" / "include"), str(src), "-o", str(exe)],
                               capture_output=True, text=True)
        if build.returncode:
            sys.exit(build.stderr)
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        print(run.stdout.strip())
        if run.returncode:
            sys.exit("FAIL: the FPU chain gives a wrong scaled value")
        print("PASS")


if __name__ == "__main__":
    main()

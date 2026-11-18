"""Exercise production CT24 destination-alpha admission against integer GS RGB math."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest



ROOT = Path(__file__).resolve().parents[1]
HW = ROOT / "upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp"

CHECKS = r"""
#include <array>
#include <cstdlib>
#include <iostream>

int main() {
    std::array<std::uint32_t, 40> setup{};
    std::uint64_t tested = 0;
    unsigned admitted = 0;
    for (unsigned a = 0; a < 4; ++a) for (unsigned b = 0; b < 4; ++b)
        for (unsigned d = 0; d < 4; ++d) {
            setup[0] = 8u | 2048u;  // ABE and COLCLAMP
            setup[3] = 1;          // CT24
            setup[7] = (a << 12u) | (b << 14u) | (1u << 16u) | (d << 18u);
            setup[9] = 255;        // unrelated FIX must not become the factor
            const auto l = classify(setup.data(), true, true);
            const bool domain =
                a < 3 && b < 3 && d < 3 && !(a == d && a < 2 && a != b);
            if (l.ok != domain || classify(setup.data(), true).ok) return 1;
            setup[3] = 0;          // CT32 can carry real destination alpha
            if (classify(setup.data(), true, true).ok) return 2;
            setup[3] = 1;
            setup[0] &= ~2048u;    // missing clamp still falls back
            if (classify(setup.data(), true, true).ok) return 3;
            if (!l.ok) continue;
            if (l.skip || l.alpha_out || l.alpha_two || l.mask != 7 || l.premul || l.fix)
                return 4;
            ++admitted;
            for (int cs = 0; cs <= 255; ++cs) for (int cd = 0; cd <= 255; ++cd) {
                const int rgb[] = {cs, cd, 0};
                const int gs = std::clamp(((rgb[a] - rgb[b]) * 128 >> 7) + rgb[d], 0, 255);
                const int src = l.src == kOne ? cs : 0, dst = l.dst == kOne ? cd : 0;
                const int fixed = std::clamp(!l.blend ? cs : l.op == 0 ? src + dst :
                                             l.op == 1 ? src - dst : dst - src, 0, 255);
                if ((l.src != kZero && l.src != kOne) ||
                    (l.dst != kZero && l.dst != kOne) || l.op > 2 || gs != fixed)
                    return 5;
                ++tested;
            }
        }
    for (unsigned datm : {0u, 256u}) for (unsigned afail : {0u, 1u, 2u, 3u}) {
        setup[0] = 128u | 512u | 64u | datm;  // DATE, ZTE and ATE; depth unmasked.
        setup[3] = 1;
        setup[6] = 0x31;
        setup[7] = (3u << 8) | (afail << 4) | 6u;
        const auto l = classify(setup.data(), true, true);
        if (!l.ok || !l.skip || l.zwrite || classify(setup.data(), true).ok) return 6;
        setup[3] = 0;
        if (classify(setup.data(), true, true).ok) return 7;
    }
    std::cout << admitted << " exact blend equations; " << tested
              << " channel cases; CT24 DATE color/depth veto preserved\n";
}
"""


class CT24Blend(unittest.TestCase):
    def test_scene_blend(self):
        cpp = HW.read_text()
        begin = cpp.index("enum Factor {")
        end = cpp.index("// PS2_GPU_HW_ONLY", begin)
        src = "#include <algorithm>\n#include <cstdint>\nfloat g_round=1.0f;\n"
        src += cpp[begin:end] + CHECKS
        with tempfile.TemporaryDirectory() as td:
            path = Path(td)
            (path/"test.cpp").write_text(src)
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++20", "-O2",
                            "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                            "-fno-sanitize-recover=all", "-no-pie",
                            str(path/"test.cpp"), "-o", str(path/"test")], check=True)
            subprocess.run([str(path/"test")], check=True,
                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))


if __name__ == "__main__":
    unittest.main()

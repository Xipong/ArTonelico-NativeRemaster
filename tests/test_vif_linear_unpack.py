"""Verify the live VIF bulk upload against the generic quadword interpreter."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess

import pytest


def test_linear_v4_32_unpack(tmp_path):
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    if not compiler or not shutil.which(compiler[0]):
        pytest.skip("C++ compiler not installed")

    source = (Path(__file__).resolve().parents[1]
              / "upstream/runtime/runtime/src/vif.cpp").read_text()
    begin = source.index("std::uint32_t element_bits(")
    limits = source[begin:source.index("std::uint32_t unpack_words(", begin)]
    begin = source.index("#if defined(__SSE4_1__)", source.index("void run_vu("))
    unpack = source[begin:source.index("\nstd::uint32_t data_words(", begin)]
    gate = "if (!masked && !(wl > cl) && !(vn == 3 && vl == 3))"
    assert unpack.count(gate) == 1

    program = tmp_path / "vif_linear.cpp"
    program.write_text("""
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <random>
#if defined(__SSE4_1__)
#include <immintrin.h>
#endif

struct Unit {
    std::uint32_t mode, cycle, num, tops, mask;
    std::uint32_t row[4], col[4];
};
struct Ctx { Unit &u; bool vu_thread; bool dry; };
using Memory = std::array<std::uint8_t, 16384>;
""" + limits + """
std::uint32_t vu_qwords(int unit) { return unit ? 1024u : 256u; }
namespace candidate {
Memory memory;
std::uint8_t g_dry_run[16384];
std::uint8_t *vu_data(int) { return memory.data(); }
""" + unpack + """
}
namespace oracle {
Memory memory;
std::uint8_t g_dry_run[16384];
std::uint8_t *vu_data(int) { return memory.data(); }
""" + unpack.replace(gate, "if (false)") + """
}
int main() {
    std::mt19937 rng(0x415431);
    std::array<std::uint32_t, 1025> words;
    for (auto &v : words) v = rng();
    for (auto &v : candidate::memory) v = rng();
    oracle::memory = candidate::memory;
    for (unsigned i = 0; i < 18000; ++i) {
        const int unit = i & 1;
        Unit a{};
        a.mode = i % 5 == 0 ? rng() & 3 : 0;
        const auto cl = rng() & 255;
        a.cycle = i % 27 == 0 ? 0 : i % 5 == 0 ? rng() & 65535 : cl * 257;
        if (i % 5 == 1 || i % 5 == 2) {
            // Large gaps, small and wide write groups, including a partial
            // final group and repeated writes after destination wrap.
            const auto wl = 1 + rng() % 32;
            a.cycle = (wl << 8) | (wl + 1 + rng() % (255 - wl));
        }
        a.num = rng() & 255;
        a.tops = rng() & 1023;
        a.mask = rng();
        for (auto &v : a.row) v = rng();
        for (auto &v : a.col) v = rng();
        Unit b = a;
        const auto offset_and_usn = rng() & 0xc000;
        const auto addr = i % 4 == 0 ? vu_qwords(unit) - 1 : rng() & 1023;
        const auto cmd = (i % 5 == 0 && (rng() & 1) ? 0x7c000000 : 0x6c000000)
            | a.num << 16 | offset_and_usn | addr;
        const bool dry = i % 31 == 0;
        candidate::unpack(unit, cmd, words.data() + (i % 4 != 0), {a, false, dry});
        oracle::unpack(unit, cmd, words.data() + (i % 4 != 0), {b, false, dry});
        assert(candidate::memory == oracle::memory);
        assert(!memcmp(candidate::g_dry_run, oracle::g_dry_run, 16384));
        assert(!memcmp(a.row, b.row, sizeof a.row) && a.num == 0 && b.num == 0);
    }
}
""")
    executable = tmp_path / "vif_linear"
    subprocess.run(compiler + ["-std=c++20", "-O2", str(program), "-o", str(executable)],
                   check=True)
    subprocess.run([str(executable)], check=True)

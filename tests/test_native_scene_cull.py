"""Check the real pre-raster aperture without a game, GPU or replacement assets."""
import os
from pathlib import Path
import shlex
import subprocess


def test_horizontal_cull_has_a_bounded_apron_without_changing_visible_projection(tmp_path):
    project = Path(__file__).resolve().parents[1]
    runtime = project / 'upstream/runtime/runtime/include'
    source = tmp_path / 'scene-cull.cpp'
    source.write_text(r'''
#include "at1_widescreen.hpp"
#include <cassert>
#include <cmath>

int main() {
    namespace cull = ps2::at1_widescreen::scene_cull;
    const auto project = [](double source_x) {
        return static_cast<int>(std::lround((1728 + source_x) * 16));
    };
    // Left/right objects wholly outside the visible aperture but inside the
    // early guard. The renderer still clips them at the same visible edge.
    assert(cull::overlaps(project(-121), project(-110)));
    assert(cull::overlaps(project(750), project(762)));
    assert(!cull::overlaps(project(-138), project(-123)));
    assert(!cull::overlaps(project(763), project(785)));
    assert(cull::overlaps(project(-100), project(750)));
    assert(!cull::overlaps(project(300), project(200)));
    assert(cull::x64(project(0)) == 80 * 64);
    assert(cull::x64(project(640)) == 560 * 64);

    // Build the source side planes of a rotated camera. Widening must not
    // invent tilt or change forward orientation: the dot with the boundary
    // ray at depth 1024 still crosses exactly at ±442 2/3 source pixels.
    const auto camera = [](double x, double z) {
        return std::array{x * 0.8 + z * 0.6, 0.0, z * 0.8 - x * 0.6};
    };
    const auto dot = [](auto a, auto b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; };
    const auto n = std::hypot(1024., 320.);
    for (double sign : {-1., 1.}) {
        const auto side = cull::widened_normal(camera(sign * 1024 / n, -320 / n),
                                               camera(-sign * 1024 / n, -320 / n));
        assert(std::abs(dot(side, side) - 1) < 1e-12);
        assert(side[1] == 0);
        assert(dot(side, camera(sign * 441, 1024)) < 0);
        assert(dot(side, camera(sign * 444, 1024)) > 0);
    }
}
''')
    binary = tmp_path / 'scene-cull'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-mavx2',
        '-Wall', '-Wextra', '-Werror', '-I' + str(runtime), str(source),
        '-o', str(binary),
    ], check=True, timeout=45)
    subprocess.run([str(binary)], check=True, timeout=5)

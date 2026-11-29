"""Check the real pre-raster aperture without a game, GPU or replacement assets."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))


def test_scene_cull_has_a_bounded_apron_without_changing_visible_projection(tmp_path):
    project = Path(__file__).resolve().parents[3]
    runtime = project / 'upstream/runtime/runtime/include'
    source = tmp_path / 'scene-cull.cpp'
    source.write_text(r'''
#include "at1_widescreen.hpp"
#include <cassert>
#include <cmath>

int main() {
    namespace cull = ps2::at1_widescreen::scene_cull;
    namespace visibility = ps2::at1_scene_visibility;
    static_assert(visibility::reject(visibility::Decision::unavailable,true));
    static_assert(!visibility::reject(visibility::Decision::unavailable,false));
    static_assert(visibility::reject(visibility::Decision::outside,false));
    static_assert(!visibility::reject(visibility::Decision::visible,true));
    constexpr auto origin=visibility::source_origin_x16;
    constexpr auto right=origin+visibility::logical_width*16;
    static_assert(visibility::horizontal(origin-1800,origin-1706));
    static_assert(!visibility::horizontal(origin-1800,origin-1707));
    static_assert(visibility::horizontal(right+1706,right+1800));
    static_assert(!visibility::horizontal(right+1707,right+1800));
    constexpr auto y0=visibility::source_origin_y16;
    constexpr visibility::Bounds core{origin,origin+32,y0,y0+32};
    constexpr visibility::Bounds fringe{origin-3000,origin-2800,y0,y0+32};
    constexpr visibility::Bounds outside{origin-3600,origin-3200,y0,y0+32};
    constexpr visibility::Bounds inverted{origin+1,origin,y0,y0+32};
    static_assert(core.visible() && core.early_decision()==visibility::Decision::visible);
    static_assert(!fringe.visible() && fringe.early_decision()==visibility::Decision::visible);
    static_assert(outside.early_decision()==visibility::Decision::outside);
    static_assert(inverted.early_decision()==visibility::Decision::unavailable);
    for (bool source_reject:{false,true}) {
        assert(!visibility::reject(core.early_decision(),source_reject));
        assert(!visibility::reject(fringe.early_decision(),source_reject));
        assert(visibility::reject(outside.early_decision(),source_reject));
        assert(visibility::reject(inverted.early_decision(),source_reject)==source_reject);
    }
    const auto project = [](int source_x) { return (1728 + source_x) * 16; };
    // Left/right objects wholly outside the visible aperture but inside the
    // early guard. The renderer still clips them at the same visible edge.
    assert(cull::overlaps(project(-191), project(-180)));
    assert(cull::overlaps(project(820), project(831)));
    assert(!cull::overlaps(project(-210), project(-192)));
    assert(!cull::overlaps(project(832), project(850)));
    assert(cull::overlaps(project(-100), project(750)));
    assert(!cull::overlaps(project(300), project(200)));
    assert(cull::x64(project(0)) == 80 * 64);
    assert(cull::x64(project(640)) == 560 * 64);

    // Compare the actual renderer transform and the integer pre-writer
    // transform at every source subpixel. No separate Qmap projection.
    namespace aperture=ps2::at1_scene_visibility;
    for (int x=0;x<=65535;++x) {
        const float local=float(x-aperture::source_origin_x16)/16.f;
        assert(aperture::project_x(local,float(aperture::logical_width)) ==
               float(cull::x64(x))/64.f);
    }
    constexpr int x0=aperture::source_origin_x16;
    static_assert(!aperture::Bounds(x0-1800,x0-1707,y0,y0+16).visible());
    static_assert(aperture::Bounds(x0-1800,x0-1706,y0,y0+16).visible());
    static_assert(aperture::Bounds(x0+10240+1706,x0+10240+1800,y0,y0+16).visible());
    static_assert(!aperture::Bounds(x0+10240+1707,x0+10240+1800,y0,y0+16).visible());
    static_assert(!aperture::Bounds(x0-16,x0,y0-16,y0).visible());
    static_assert(!aperture::Bounds(x0-16,x0,y0+448*16,y0+448*16+16).visible());

    constexpr auto y = cull::source_origin_y16;
    constexpr auto height = cull::logical_height * 16;
    // 448 * 16 * 8/45 = 1274.31 GS subpixels. Test both adjacent
    // representable endpoints, including simultaneous X and Y fringe.
    static_assert(cull::overlaps(project(-191), project(-180), y-1290, y-1274));
    static_assert(!cull::overlaps(project(-191), project(-180), y-1290, y-1275));
    static_assert(cull::overlaps(project(820), project(831), y+height+1274, y+height+1290));
    static_assert(!cull::overlaps(project(820), project(831), y+height+1275, y+height+1290));
    static_assert(!cull::overlaps(project(832), project(850), y-1290, y-1274));
    static_assert(!cull::overlaps(project(20), project(60), y+1, y));

    // Build the source side planes of a rotated camera. Widening must not
    // invent tilt or change forward orientation: the dot with the boundary
    // ray at depth 1024 crosses at ±512 source pixels.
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
        assert(dot(side, camera(sign * 511, 1024)) < 0);
        assert(dot(side, camera(sign * 513, 1024)) > 0);
    }
    // At 8:3, the screen covers [-320,960) and the guard reaches
    // (-448,1088). Keep the per-family left-inclusion distinction.
    constexpr float ultra = at1::camera::x_scale({8,3});
    static_assert(!visibility::horizontal(project(-321),project(-320),false,ultra));
    static_assert(visibility::horizontal(project(-321),project(-320),true,ultra));
    static_assert(!visibility::horizontal(project(960),project(961),true,ultra));
    static_assert(!visibility::horizontal_apron(project(-470),project(-448),ultra));
    static_assert(visibility::horizontal_apron(project(-470),project(-448)+1,ultra));
    static_assert(visibility::horizontal_apron(project(1088)-1,project(1090),ultra));
    static_assert(!visibility::horizontal_apron(project(1088),project(1090),ultra));
    for (const auto &[scale,edge] : std::array{std::pair{.5f,768.0},std::pair{.875f,384.0/.875}}) {
        const auto side = cull::widened_normal(camera(1024 / n, -320 / n),
                                               camera(-1024 / n, -320 / n),scale);
        assert(std::abs(dot(side,camera(edge,1024)))<1e-12);
        assert(dot(side,camera(edge-.0625,1024))<0);
        assert(dot(side,camera(edge+.0625,1024))>0);
    }
    const auto tilted = [](double y, double z) {
        return std::array{0.0, .8*y + .6*z, .8*z - .6*y};
    };
    const auto bottom_length = std::hypot(1024., 224.);
    const auto bottom = cull::widened_bottom_normal(tilted(1024./bottom_length, -224./bottom_length),
                                                   tilted(0., -1.));
    const auto edge = 224. + 448. * 8. / 45.;
    assert(std::abs(dot(bottom,bottom) - 1) < 1e-12);
    assert(std::abs(dot(bottom,tilted(edge,1024.))) < 1e-12);
    assert(dot(bottom,tilted(edge-.0625,1024.)) < 0);
    assert(dot(bottom,tilted(edge+.0625,1024.)) > 0);
}
''')
    binary = tmp_path / 'scene-cull'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-mavx2',
        '-Wall', '-Wextra', '-Werror', '-I' + str(project / 'native'), '-I' + str(runtime), str(source),
        '-o', str(binary),
    ], check=True, timeout=45)
    subprocess.run([str(binary)], check=True, timeout=5)

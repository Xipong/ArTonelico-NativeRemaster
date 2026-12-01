"""Side geometry is admitted by the display chart, not the last working bank."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from cpp_source import scope


def test_side_geometry_survives_a_narrow_working_target(tmp_path):
    runtime = Path(__file__).resolve().parents[3] / "upstream/runtime/runtime"
    draw = (runtime / "src/render/gpu/hwdraw.cpp").read_text()
    chart = draw[draw.index("struct SceneOutput {"):draw.index("} scene_output;") + len("} scene_output;")]
    project = draw[draw.index("float scene_project_x("):draw.index("std::uint32_t scene_projected_edge(")]
    scissor = draw[draw.index("bool scene_full_x_scissor("):draw.index("// Feedback is a copy")]
    admit = scope(draw,"bool scene_unclipped_visible(")
    source = tmp_path / "wide-ingress.cpp"
    source.write_text(r'''
#include "at1_camera_projection.hpp"
#include "at1_scene_visibility.hpp"
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace ps2::renderer::gpu::hw {
namespace live {
struct WorkingTarget {
    std::uint32_t width,height,logical_w,logical_h;
    bool widescreen;
    float x_scale = 1.f;
    bool on = true;
} SC;
''' + chart + project + scissor + r'''
}
float f(std::uint32_t u) { return std::bit_cast<float>(u); }
''' + admit + r'''
void witness() {
    using namespace live;
    const auto bits=[](float v) { return std::bit_cast<std::uint32_t>(v); };
    scene_output={2560,1440,640,448,true,.75f};
    SC={2560,1440,640,448,true,.75f};
    std::uint32_t s[40]{}, triangle[28]{}, sprite[28]{};
    s[2]=640; s[3]=1; s[10]=639u<<16; s[11]=447u<<16;
    triangle[4]=bits(-96); triangle[6]=bits(-64); triangle[8]=bits(-96);
    triangle[5]=bits(42); triangle[7]=bits(45); triangle[9]=bits(70);
    sprite[1]=1; sprite[4]=bits(704); sprite[5]=bits(42);
    sprite[6]=bits(32); sprite[7]=bits(28);
    const char *reason=nullptr;
    const auto rejected=[&](const std::uint32_t *record,std::string_view expected) {
        reason=nullptr;
        assert(!scene_unclipped_visible(s,record,0,&reason));
        assert(reason && std::string_view(reason)==expected);
    };
    assert(scene_unclipped_visible(s,triangle,0,&reason));
    assert(scene_unclipped_visible(s,sprite,0,&reason));
    // A non-display attachment has a smaller classic logical chart.
    SC={512,128,256,64,false};
    assert(scene_unclipped_visible(s,triangle,0,&reason));
    assert(scene_unclipped_visible(s,sprite,0,&reason));
    // Preserve the configured projection, side coverage and both scissors.
    triangle[6]=bits(-107);
    triangle[4]=triangle[8]=bits(-108);
    rejected(triangle,"outside native aperture");
    sprite[4]=bits(747);
    rejected(sprite,"outside native aperture");
    // The same records are inside a wider drawable's chart, even while the
    // offscreen attachment remains classic. The exact new edge is exclusive.
    scene_output.x_scale=.625f;
    assert(scene_unclipped_visible(s,triangle,0,&reason));
    assert(scene_unclipped_visible(s,sprite,0,&reason));
    sprite[4]=bits(832);
    rejected(sprite,"outside native aperture");
    sprite[4]=bits(704);
    s[10]=1u | (638u<<16);
    rejected(sprite,"non-full horizontal scissor");
    s[10]=639u<<16;
    s[11]=72u | (447u<<16);
    rejected(sprite,"outside native aperture");
    s[11]=447u<<16;
    s[2]=256;
    rejected(sprite,"target layout");
    s[2]=640;
    s[3]=2;
    rejected(sprite,"target layout");
    s[3]=1;
    scene_output.x_scale=1.f;
    SC={2560,1440,640,448,true,.75f}; // stale wide target cannot override 4:3
    rejected(sprite,"no wide extent");
    scene_output.x_scale=.625f;
    scene_output.widescreen=false; // projection cannot grant source authority
    rejected(sprite,"no wide extent");
}
}
int main() { ps2::renderer::gpu::hw::witness(); }
''')
    binary = tmp_path / "wide-ingress"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20",
        "-Wall", "-Wextra", "-Werror", "-I" + str(runtime / "include"), "-I" + str(runtime.parents[2] / "native"),
        str(source), "-o", str(binary),
    ], check=True, timeout=45)
    subprocess.run([str(binary)], check=True, timeout=5)

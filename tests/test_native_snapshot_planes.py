"""Check the exact destination Z decision used by both production snapshot emitters."""
import os
from pathlib import Path
import shlex
import subprocess


def test_exact_z_snapshot_is_needed_only_for_shader_depth_reads(tmp_path):
    root = Path(__file__).resolve().parents[1]
    runtime = root / "upstream/runtime/runtime/src/gs/gpu"
    draw = (runtime / "hwdraw.cpp").read_text()
    decision = draw[draw.index("bool scene_copy_exact_depth("):draw.index("bool split_draws(")]
    shader = (runtime / "hwdraw.wgsl").read_text()
    # A fixed-function depth test still runs without a copy. The exact
    # shader must not sample dst_depth on ZTST=ALWAYS, and reject NEVER.
    exact = shader[shader.index("if (BMODE==5u) {"):shader.index("    if (STORAGE_DEPTH)")]
    assert exact.index("if (test==0u) { discard; }") < exact.index("if (test>=2u)") < exact.index("textureLoad(dst_depth")
    assert "copy.copy_exact_depth=scene_copy_exact_depth(look);" in draw
    assert "copy.copy_exact_depth = scene_copy_exact_depth(l);" in draw
    assert "if (copy_destination) {" in draw
    assert "if(op.copy_exact_depth) {\n                from.texture" in draw
    source = tmp_path / "snapshot-planes.cpp"
    source.write_text("""
#include <cassert>
struct Look { bool storage_depth, native_compose; unsigned ztest; };
""" + decision + """
int main() {
    for (unsigned z = 0; z <= 2; ++z) {
        assert(!scene_copy_exact_depth({false, false, z}));
        assert(scene_copy_exact_depth({true, false, z}));
        assert(scene_copy_exact_depth({false, true, z}) == (z != 0));
        assert(scene_copy_exact_depth({true, true, z}));
    }
}
""")
    binary = tmp_path / "snapshot-planes"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20",
        "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary),
    ], check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=10)

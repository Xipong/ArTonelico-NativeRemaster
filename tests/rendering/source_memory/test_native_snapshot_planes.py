"""Check the exact destination Z decision used by both production snapshot emitters."""
import os
import re
from pathlib import Path
import shlex
import subprocess


def test_exact_z_snapshot_is_needed_only_for_shader_depth_reads(tmp_path):
    root = Path(__file__).resolve().parents[3]
    runtime = root / "upstream/runtime/runtime/src/gs/gpu"
    draw = (runtime / "hwdraw.cpp").read_text()
    decision = draw[draw.index("bool scene_copy_exact_depth("):draw.index("bool split_draws(")]
    shader = (runtime / "hwdraw.wgsl").read_text()
    # A fixed-function depth test still runs without a copy. The exact
    # shader must not sample dst_depth on ZTST=ALWAYS, and reject NEVER.
    exact = shader[shader.index("if (BMODE==5u) {"):shader.index("    if (STORAGE_DEPTH)")]
    assert exact.index("if (test==0u) { discard; }") < exact.index("if (test>=2u)") < exact.index("textureLoad(dst_depth")
    # Check every destination snapshot producer, including the one emitted
    # after native geometry clipping. Each must use the same depth decision.
    producers = draw.split("push_op(LOp::Copy,")[1:]
    assert producers
    for producer in producers:
        assert re.match(r"[^;]+;\s*copy\.copy_exact_depth\s*=\s*scene_copy_exact_depth\(\w+\);", producer)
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


def test_scene_binding_reuse_requires_all_live_handles_to_match(tmp_path):
    root = Path(__file__).resolve().parents[3]
    draw = (root / "upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp").read_text()
    cache = draw[draw.index("struct SceneBindingKey {"):draw.index("WGPUBindGroup src_group_of(")]
    source = tmp_path / "scene-bindings.cpp"
    source.write_text(r"""
#include <cassert>
#include <initializer_list>
#include <utility>
using WGPUBuffer = int *;
using WGPUTextureView = int *;
using WGPUBindGroup = int *;
static unsigned live_groups, created, released;
namespace memlog {
void del_group(WGPUBindGroup group) {
    assert(group);
    --live_groups;
    ++released;
    delete group;
}
}
""" + cache + r"""
int main() {
    int base[8]{}, other[8]{};
    SceneBindingKey key{&base[0], &base[1], &base[2], &base[3], &base[4],
                        &base[5], &base[6], &base[7]};
    const auto create = [] { ++live_groups; ++created; return new int(created); };
    {
        LastSceneBinding cache;
        bool hit = true;
        auto first = cache.get(key, create, hit);
        assert(*first == 1 && !hit && live_groups == 1);
        for (int i=0; i<200; ++i)
            assert(cache.get(key, create, hit)==first && hit);
        assert(created==1 && released==0);
        const auto fields = {&SceneBindingKey::setup, &SceneBindingKey::arena,
            &SceneBindingKey::view, &SceneBindingKey::pixels, &SceneBindingKey::levels,
            &SceneBindingKey::source, &SceneBindingKey::destination, &SceneBindingKey::depth};
        unsigned i=0;
        for (auto field: fields) {
            key.*field=&other[i++];
            assert(*cache.get(key, create, hit)==int(i+1) && !hit && live_groups==1);
        }
    }
    assert(created==9 && released==created && live_groups==0);
}
""")
    binary = tmp_path / "scene-bindings"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20",
        "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary),
    ], check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=10)

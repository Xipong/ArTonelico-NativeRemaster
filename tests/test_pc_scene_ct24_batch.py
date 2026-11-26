"""Production CT24 mirror admission/batching; GPU allocation is recorded only.

The independent coverage oracle compares every logical cell, including holes.
Real shader/pixel validation is a separate offscreen WGPU test.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from test_pc_scene_sprite_owner import RUNTIME_INCLUDE, portrait_state, portrait_types, scope

ROOT = Path(__file__).resolve().parents[1]


def source():
    cpp = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
    h = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/hwdraw.hpp').read_text()
    code = '''#include <algorithm>
#include <array>
#include <bitset>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <vector>
#include "at1_hud_packets.hpp"
#include "scene_feedback_apron.hpp"
using namespace ps2::gs::gpu::hw;
using WGPUTexture=void*;using WGPUTextureView=void*;
struct Gen {unsigned id;};
'''
    code += scope(cpp, 'struct Rect {') + ';\n'
    code += h[h.index('using SceneUploadParams'):h.index('// One canonical disjoint-upload')]
    code += portrait_types(h)
    for sig in ('void pages_of(', 'std::bitset<512> pages_bytes('):
        code += scope(cpp, sig) + '\n'
    code += 'namespace live {\nusing Pg=std::bitset<512>;\n'
    for sig, tail in (('struct Scene {', ' SC;'), ('struct DeferredScene {', ' SD, SD2;'),
                      ('auto retained_scenes()', ''),
                      ('struct SceneMirrorBatch {', ' scene_mirrors;')):
        code += scope(cpp, sig) + tail + '\n'
    code += portrait_state(cpp)
    code += cpp[cpp.index('constexpr unsigned kSceneCt24MirrorLimit'):cpp.index('struct SceneWork {')]
    code += '''struct LOp {unsigned param=0,after=0;Gen *g=nullptr;unsigned rect[4]{};};
struct {unsigned ct24_mirrors=0,at=0;std::vector<LOp> ops;std::uint64_t fringe_lifetime=1;} LV;
struct {bool scene_canvas=true;} g_gpu;
bool allocate_ok=true;
std::vector<std::vector<unsigned>> parameters;
unsigned params(const std::initializer_list<unsigned> &p){parameters.emplace_back(p);return unsigned(parameters.size()-1);}
LOp *scene_canvas_op(Gen &g,unsigned x,unsigned y,unsigned w,unsigned h){
 if(!allocate_ok)return nullptr;
 LV.ops.push_back({0,LV.at,&g,{x,y,w,h}});return &LV.ops.back();
}
'''
    for sig in ('Rect unite(', 'std::size_t scene_merge_regions(', 'void scene_merge_upload_regions(', 'void scene_refuse(', 'Pg scene_pages(',
                'Rect scene_ct24_upload(', 'Rect scene_upload_rebase(', 'float scene_project_x(',
                'std::uint32_t scene_projected_edge(', 'std::uint32_t scene_x_edge(',
                'std::uint32_t scene_edge('):
        code += scope(cpp, sig) + '\n'
    # There is an earlier forward declaration; take the actual function body.
    begin = cpp.index('bool scene_mirror_upload(', cpp.index('Rect scene_upload_rebase('))
    code += scope(cpp[begin:], 'bool scene_mirror_upload(') + '\n}\n'
    for sig in ('void scene_begin_uploads(', 'void scene_end_uploads(', 'void scene_writer('):
        code += scope(cpp, sig) + '\n'
    return code + (ROOT / 'tests/pc_scene_ct24_batch.inc').read_text()


class SceneCt24Batch(unittest.TestCase):
    def test_production_batch_and_exact_coverage(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'batch.cpp').write_text(source())
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                            '-I' + str(RUNTIME_INCLUDE), '-I' + str(ROOT/'upstream/runtime/runtime/src/gs/gpu'),
                            str(root / 'batch.cpp'), '-o', str(root / 'batch')],
                           check=True, timeout=90)
            subprocess.run([str(root / 'batch')], check=True, timeout=30,
                           env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))


if __name__ == '__main__':
    unittest.main()

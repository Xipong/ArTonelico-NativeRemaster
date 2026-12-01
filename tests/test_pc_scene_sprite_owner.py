"""Native scene retention and wrapped local-copy intake; no GPU or game assets."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'
RUNTIME_INCLUDE = RUNTIME / 'runtime/include'
GPU = RUNTIME / 'runtime/src/gs/gpu'


def scope(s,signature):
    start=s.index(signature);p=s.index('{',start);level=1;e=p+1
    while level:
        level+=(s[e]=='{')-(s[e]=='}');e+=1
    return s[start:e]


def portrait_types(h):
    return h[h.index('inline constexpr unsigned kScenePortraitLimit'):h.index('struct SceneBatch {')]


def portrait_state(cpp):
    # Keep the real discard/reset state used by ordinary scene ownership.
    return cpp[cpp.index('constexpr std::size_t kNoPortraitField'):cpp.index('void scene_portrait_record(')]


def source():
    cpp = (GPU / 'hwdraw.cpp').read_text()
    gpu = (GPU / 'gpu.cpp').read_text()
    hd = (GPU / 'at1_hd_gpu.inc').read_text()
    return '\n'.join([
        '''#include <bitset>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include "hwdraw.hpp"
#include "native_image_binding.hpp"
#include "at1_camera_projection.hpp"
#include "scene_feedback_apron.hpp"
#include "native_memory_bridge.hpp"

// Only page coverage is observed here. Use in-page offsets, not GPU swizzling.
namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out) {
    out.resize(2048);
    for (unsigned i = 0; i < out.size(); ++i) out[i] = i * 4;
}
}
void at1HalBufferRelease(At1HalBuffer) { std::abort(); }
void at1HalTextureRelease(At1HalTexture) { std::abort(); }
void at1HalTextureViewRelease(At1HalTextureView) { std::abort(); }
namespace authored_scene { void invalidate_layout() {} }
namespace ps2::gs::gpu::hw {
void scene_dialogue_cancel() {} // This fixture never opens a dialogue capture.
struct Gen {
    unsigned id;
    std::uint64_t color_resource{};
    unsigned w = 0, h = 0, logical_w = 0, logical_h = 0;
    bool widescreen = false;
    bool obsolete_extent = false;
    At1HalTextureView color_view = nullptr;
    At1HalTexture depth = nullptr;
    bool depth_owner = false;
    std::uint64_t source_snapshot_bytes = 0;
    ::at1::dialogue_scene::Receipt dialogue_paint{};
    ::at1::presented_geometry::Roster pointer_roster{};
    desktop_input::GeometryReceipt pointer_geometry{};
    std::uint64_t pointer_write_frame{};
    std::shared_ptr<const void> motion{};
    void release_source_snapshot() { source_snapshot_bytes = 0; }
    std::weak_ptr<const void> sealed_color{};
    native_memory::Layout memory_layout{};
};
std::vector<At1HalBindGroup> released_groups;
namespace memlog {
void del_group(At1HalBindGroup group) { released_groups.push_back(group); }
void del_texture(At1HalTexture texture) { at1HalTextureRelease(texture); }
}
namespace live {
using Pg = std::bitset<512>;
''',
        scope(cpp, 'struct Scene {') + ' SC;',
        cpp[cpp.index('struct DeferredScene {'):cpp.index('template<class Owner>\nbool same_depth_layout(')],
        portrait_state(cpp),
        scope(cpp, 'struct SceneTransferBatch {') + ' scene_transfers;',
        '''// Allocation and attachment copy-on-write require the GPU and are not under test.
Gen *writable_scene(Gen *g) { assert(g && g->sealed_color.expired()); return g; }
struct { bool empty() const { return true; } } native_memory_bridge;
struct LOp {
    enum Kind { SceneCanvas, SourceWrite, MemoryImport } kind;
    unsigned after;
    Gen *g;
    At1HalBindGroup canvas_group;
    At1HalTexture canvas_scratch;
    native_memory::Layout memory_layout;
    std::uint64_t motion_epoch{};
    bool motion_host_import{};
    std::shared_ptr<const native_memory::Coverage> memory_coverage;
};
struct {
    std::vector<std::unique_ptr<Gen>> retired;
    std::array<std::unique_ptr<Gen>, 4> recycled;
    std::vector<LOp> ops;
    std::vector<std::shared_ptr<const void>> authored, sealed_colors;
    std::vector<native_image::TextureLease> native_images;
    std::vector<unsigned> vertices, setups, runs, title_coats, title_recordings;
    unsigned cursor = 0, at = 0;
    std::uint64_t fringe_lifetime = 1;
    std::uint64_t shadow_recording = 1;
    bool fringe_prepared = false;
    bool motion_capture = false;
    std::uint64_t motion_epoch = 1;
    struct { unsigned width{}, height{}; } replay_scratch;
    struct SeedSlot { std::shared_ptr<const void> storage; bool handed_off{}; };
    struct CanvasSlot { std::shared_ptr<const void> ink; bool handed_off{}; };
    struct { std::array<SeedSlot, 3> slots{}; } motion_seeds;
    struct { std::array<SeedSlot, 6> slots{}; } motion_depths;
    struct { std::array<CanvasSlot, 24> slots{}; } motion_canvases;
} LV;
void retire_idle_shadows(std::pair<std::uint32_t,std::uint32_t>) {} // No GPU scratch in this fixture.
void release_idle_source_snapshots() {}
void recycle_source_snapshot(Gen *) {}
''',
        *(scope(cpp, sig) for sig in ('void pointer_color_revoke(', 'LOp &push_op(', 'void scene_refuse(', 'void scene_import_transfer(')),
        '''} // namespace live
// Native surface allocation/readback is exercised by native-display-surfaces
// and native-surface-material. This legacy alias fixture has no such owners.
SceneColorRead scene_read_color(std::uint64_t) { std::abort(); }
void scene_restore_surfaces() {
    for (const auto &surface:live::source_surfaces) assert(!surface.color);
}
''',
        *(scope(cpp, sig) for sig in (
            'static void scene_reset_work(', 'static void scene_retain_work(', 'void scene_extent(',
            'ScenePicture scene_picture(', 'void scene_submitted()', 'void scene_position(',
            'void scene_begin_uploads()', 'void scene_writer(', 'void scene_end_uploads()')),
        scope(cpp[cpp.index('void scene_extent(')+1:], 'void scene_extent('),
        scope(cpp, 'std::bitset<512> pages_bytes('),
        '''} // namespace ps2::gs::gpu::hw
namespace ps2::gs::gpu {
enum {PSMCT16=2, PSMCT16S=10, PSMT8=19, PSMT4=20, PSMT8H=27, PSMT4HL=36, PSMT4HH=44, PSMZ16=50, PSMZ16S=58};
''',
        scope(gpu, 'struct Range {') + ';',
        *(scope(gpu, sig) for sig in ('void page_size(', 'Range pages(', 'template<class Visitor>\nvoid for_each_copy_write_range(')),
        scope(hd, 'std::uint32_t hd_write_mask('),
        scope(gpu, 'static std::uint32_t fringe_transfer_mask('),
        '''struct State { std::uint64_t bitbltbuf, trxpos, trxreg; };
enum { kWhyCopy, kWhyFlush };
enum Pipeline { kPriorWork, kCopyRead, kCopyWrite };
struct Command { Pipeline pipeline; unsigned x, y, param; };
std::vector<Command> g_commands;
unsigned g_why, g_scale = 1;
bool g_pc_scene = true;
constexpr unsigned kMemorySize = 4u << 20, g_copy_words = 1u << 20, g_field_words = 1u << 19;
std::bitset<512> render_writes, identity_writes;
void flush_all() {}
// Image alias publication is covered by the real runtime materialization
// fixture. These local-copy cases start with no uploaded source images.
void materialize_images(const Range & = {0,kMemorySize},bool = false) {}
void mark_rendered(const Range &r) { render_writes |= hw::pages_bytes(r.lo, r.hi); }
void stamp_pages(const Range &r) { identity_writes |= hw::pages_bytes(r.lo, r.hi); }
namespace stat { constexpr bool g_on = false; void local_copy(unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned) {} }
bool hd_tracking() { return false; }
struct NoHD {
    void local_copy(const unsigned *, const unsigned *) { std::abort(); }
    void invalidate(std::uint64_t, std::uint64_t, std::uint32_t) { std::abort(); }
} g_hd, g_battle_probe;
unsigned push_params(std::initializer_list<unsigned>) { return 0; }
''',
        scope(gpu, 'void dispatch_linear('),
        scope(gpu, 'void local_copy(const State &s)'),
        '} // namespace ps2::gs::gpu\n',
    ])


class Owner(unittest.TestCase):
    def test_production_owner(self):
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp)
            (p / 'test.cpp').write_text(source() + (ROOT / 'tests/pc_scene_sprite_owner.inc').read_text())
            subprocess.run([
                os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                '-I' + str(RUNTIME_INCLUDE), '-I' + str(RUNTIME / 'engine/include'), '-I' + str(ROOT/'native'),
                '-I' + str(GPU), '-I' + str(ROOT / 'native/hal/include'),
                str(p / 'test.cpp'), '-o', str(p / 'test'),
            ], check=True)
            subprocess.run([str(p / 'test')], check=True, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))


if __name__ == '__main__':
    unittest.main()

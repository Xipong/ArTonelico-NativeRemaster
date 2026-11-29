"""Compile actual gpu.cpp against a fake C API; never link/launch GPU or game.

Run via scripts/agent-storage. AT1_RUNTIME_ROOT/AT1_WGPU_ROOT override shared
source/SDK discovery; AT1_SHADER_STARTUP_SANITIZE=1 enables ASan+UBSan (use g++).
"""
from __future__ import annotations

import os
from pathlib import Path
import shlex
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[1]
WORK = Path('/home/xipong/agent-work-main')
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'tests/vendor/wgpu-native'))


def integration_source() -> str:
    """Compile the real host startup prefix/attach and GS/system seams only.

    SDL and GPU are inert CPU fixtures. The complete gpu.cpp gets its separate
    fake-C-API executable below; this checks target plumbing and init ownership.
    """
    gs = (RUNTIME / 'runtime/src/gs/gs.cpp').read_text()
    host = (RUNTIME / 'host/window.cpp').read_text()
    system = (RUNTIME / 'runtime/src/system.cpp').read_text()

    def between(source, start, end):
        return start + source.split(start, 1)[1].split(end, 1)[0]

    from cpp_source import scope

    # Include the two startup entries, not unrelated Qmap readiness helpers
    # between init and render_reset in the full GS translation unit.
    init = '\n'.join(scope(gs, signature) for signature in
                     ('static void init_for_window(', '\nvoid init() {'))
    attach = between(gs, 'bool attach_window(int kind,', 'void resize_window(')
    host_attach = between(host, 'bool attach_gpu() {', 'std::uint8_t axis(')
    prefix = host.split('int run_window(const std::function<int()> &emulate) {', 1)[1].split('    const bool threads =', 1)[0]
    wrappers = '\n'.join(line for line in system.splitlines()
                         if line.startswith(('bool attach_window(const WindowTarget &', 'void init_graphics()')))
    return r'''
#include "gs/gpu/gpu.hpp"
#include "at1_geometry.hpp"
#include "ps2/native_video.hpp"
#include "ps2/os.hpp"
#include "at1_native_ui.hpp"
#include "at1_window_ui.hpp"
#include "at1_hud_packets.hpp"
#include "at1_battle_numbers.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace fake {
int checks = 0, tables = 0, inits = 0, attaches = 0;
bool wm_ok = true, expect_target = true, gpu_ready = true;
int subsystem = 1;
void *hinstance = reinterpret_cast<void *>(10), *hwnd = reinterpret_cast<void *>(11);
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
}
namespace at1::native_packets {
void reset() { throw std::runtime_error("startup must register, not execute, the packet reset callback"); }
}
namespace ps2 {
Options g_options;
std::uint64_t frame_count() { return 77; }
std::uint64_t frames_run() { return frame_count(); }
}
namespace ps2::gif {
bool authored_path3_boundary() {
    throw std::runtime_error("startup must register, not execute, the PATH3 prefix callback");
}
}
namespace ps2::dmac {
std::uint32_t read(std::uint32_t) {
    throw std::runtime_error("startup must register, not execute, the DMA prefix callback");
}
}
namespace ps2::at1_scene_capture {
void configure(bool, decltype(&ps2::frames_run)) {}
}
namespace ps2::at1_system_menu {
bool rasterize_pc_glyph(char32_t, ::at1::native_ui::Glyph &) {
    throw std::runtime_error("startup must register, not execute, the glyph callback");
}
}
namespace ps2::gs {
void build_tables() { ++fake::tables; }
bool consume_native_packet(std::uint64_t, std::span<const std::uint8_t>) {
    throw std::runtime_error("startup must register, not execute, the packet callback");
}
bool submit_native_ui(const ::at1::native_ui::Canvas &) {
    throw std::runtime_error("startup must register, not execute, the canvas callback");
}
bool submit_window_ui(const ::at1::window_ui::Canvas &) {
    throw std::runtime_error("startup must register, not execute, the window canvas callback");
}
bool submit_dialogue(::at1::dialogue_scene::Edge, const ::at1::dialogue_scene::Ticket &) {
    throw std::runtime_error("startup must register, not execute, the dialogue callback");
}
bool submit_battle_numbers(const ::at1::battle_numbers::Draw &) {
    throw std::runtime_error("startup must register, not execute, the battle numbers callback");
}
bool submit_world_geometry(Cpu &,unsigned,const scene_source::WorldDraw &) { std::abort(); }
bool submit_world_material(Cpu &,unsigned,const scene_source::MaterialTail &) { std::abort(); }
void retire_world_geometry(std::uint32_t,unsigned) { std::abort(); }
bool prepare_world_uv(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &) { std::abort(); }
bool resolve_world_uv(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                      std::span<std::array<std::uint32_t,2>>) { std::abort(); }
bool prepare_world_geometry(const scene_source::WorldMeshResource &) { std::abort(); }

namespace gpu {
Mode g_current_mode = Mode::off;
bool init(Mode m, const SurfaceTarget *target) {
    ++fake::inits;
    fake::check(bool(target) == fake::expect_target, "actual target not available at initial GPU selection");
    if (target) fake::check(target->kind == SurfaceTarget::Win32 && target->display == fake::hinstance &&
                            target->surface == fake::hwnd && target->width == 1920 && target->height == 1080,
                            "actual HWND/drawable lost between host and GPU startup");
    g_current_mode = fake::gpu_ready ? m : Mode::off;
    return fake::gpu_ready;
}
bool attach_surface(const SurfaceTarget &target) {
    fake::check(fake::inits == 1, "attach preceded init or repeated GPU startup");
    fake::check(target.kind == SurfaceTarget::Win32 && target.surface == fake::hwnd, "attach target differs from startup");
    ++fake::attaches;
    return true;
}
}
''' + init + attach + r'''
}
namespace ps2 {
''' + wrappers + r'''
}
#define SDL_VIDEO_DRIVER_WINDOWS 1
constexpr int SDL_SYSWM_WINDOWS = 1;
struct SDL_SysWMinfo {
    int version, subsystem;
    struct { struct { void *hinstance, *window; } win; } info;
};
void SDL_VERSION(int *v) { *v = 1; }
bool SDL_GetWindowWMInfo(void *, SDL_SysWMinfo *info) {
    fake::check(fake::inits == 0, "graphics started before host target discovery");
    info->subsystem = fake::subsystem;
    info->info.win = {fake::hinstance, fake::hwnd};
    return fake::wm_ok;
}
void SDL_GetWindowSizeInPixels(void *, int *w, int *h) { *w = 1920; *h = 1080; }
const char *SDL_GetError() { return "fake WMInfo unavailable"; }
void *g_window = reinterpret_cast<void *>(1);
bool g_gpu_present = false;
struct { bool start() { return true; } void finish() {} } g_frame_log;
''' + host_attach + '\nint host_startup() {\n' + prefix + r'''
    (void)want_native_snapshot;
    (void)want_present_capture;
    (void)drain_diagnostic_sources;
    return 0;
}
int main(int argc, char **argv) {
    using fake::check;
    try {
        if (argc != 2) return 3;
        const std::string mode = argv[1];
        const bool headless = mode == "headless";
        const bool refused = mode == "wm-failure" || mode == "unsupported" || mode == "gpu-failure";
        for (const char *key : {"PS2_SDL_RENDERER", "PS2_GS", "PS2_SCALE"}) unsetenv(key);
        if (mode == "retired-env") {
            setenv("PS2_SDL_RENDERER", "software", 1);
            setenv("PS2_GS", "pcsx2", 1);
            setenv("PS2_SCALE", "6", 1);
        } else if (mode == "wm-failure") fake::wm_ok = false;
        else if (mode == "unsupported") fake::subsystem = 99;
        else if (mode == "gpu-failure") fake::gpu_ready = false;
        else if (headless) fake::expect_target = false;
        else if (mode != "native") return 3;
        bool failed = false;
        try {
            if (headless) ps2::init_graphics();
            else failed = host_startup() != 0;
        } catch (const std::runtime_error &e) {
            check(mode == "gpu-failure" && std::string(e.what()).find("native GPU initialization failed") != std::string::npos,
                  "unexpected native startup failure");
            failed = true;
        }
        check(failed == refused, "native startup failure was not propagated");
        if (!refused) {
            ps2::init_graphics(); ps2::gs::init();
            check(fake::tables == 1 && fake::inits == 1, "GPU startup ownership is not singular");
            check(g_gpu_present == !headless && fake::attaches == int(!headless), "native target attach contract changed");
        } else {
            check(!g_gpu_present && fake::attaches == 0, "failed startup retained a presentation route");
            check(fake::inits == int(mode == "gpu-failure"), "unusable native window initialized a renderer");
        }
        const bool native_ink = !refused;
        namespace world = ps2::at1_geometry;
        check(world::world_submit.load() == (native_ink ? ps2::gs::submit_world_geometry : nullptr) &&
              world::world_material.load() == (native_ink ? ps2::gs::submit_world_material : nullptr) &&
              world::world_retire.load() == (native_ink ? ps2::gs::retire_world_geometry : nullptr) &&
              world::world_uv_prepare.load() == (native_ink ? ps2::gs::prepare_world_uv : nullptr) &&
              world::world_uv_resolve.load() == (native_ink ? ps2::gs::resolve_world_uv : nullptr) &&
              world::world_mesh_prepare.load() == (native_ink ? ps2::gs::prepare_world_geometry : nullptr),
              "persistent world callback registration does not follow successful startup");
        check(::at1::native_ui::submitter.load() == (native_ink ? ps2::gs::submit_native_ui : nullptr),
              "native canvas callback registration does not follow successful startup");
        check(::at1::window_ui::submitter.load() == (native_ink ? ps2::gs::submit_window_ui : nullptr),
              "native window canvas callback registration does not follow successful startup");
        check(::at1::battle_numbers::submitter.load() == (native_ink ? ps2::gs::submit_battle_numbers : nullptr),
              "battle numbers callback registration does not follow successful startup");
        check(::at1::native_ui::rasterizer.load() == (native_ink ? ps2::at1_system_menu::rasterize_pc_glyph : nullptr),
              "native font callback registration does not follow successful startup");
        check(::at1::native_ui::packet_consumer::consume.load() == (native_ink ? ps2::gs::consume_native_packet : nullptr),
              "native packet callback registration does not follow successful startup");
        check(::at1::native_ui::packet_consumer::invalidate_claims.load() == (native_ink ? ::at1::native_packets::reset : nullptr),
              "native packet reset registration does not follow successful startup");
        check(::at1::hud_packets::source_frame() == (native_ink ? 78 : 0),
              "HUD packet provider must expose the next source frame after successful startup");
        std::printf("graphics startup integration CPU: PASS (%s; %d assertions)\n", mode.c_str(), fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "graphics startup integration CPU: FAIL: %s\n", e.what()); return 1;
    }
}
'''


class ShaderStartupCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        cls.binary = Path(out) / 'shader-startup-cpu'
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_SHADER_STARTUP_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        from cpp_source import scope
        gpu = RUNTIME / 'runtime/src/gs/gpu/gpu.cpp'
        production = gpu.read_text()
        # The registered scratch upload callback likewise retains IMAGE and
        # submit code. Stub only its gameplay body; keep registration and the
        # RGB24 compute/render pipeline startup under test.
        scratch = scope(production, 'upload_authored_rgb24_scratch = [](')
        scratch_stub = 'upload_authored_rgb24_scratch = [](std::uint32_t, std::span<const std::uint8_t>) -> bool { std::abort(); }'
        # Model only discovery of a side-by-side Windows compiler DLL. Backend
        # selection, descriptor configuration, and scheduling still use gpu.cpp.
        dxc = scope(production, 'static std::string find_dxc()')
        # Startup registers a source lookup callback that retains the resolver.
        # Link its exact production body; Consumer startup failure injection stays
        # in the fixture, so linking the full Consumer translation unit would clash.
        resolver = scope((gpu.parent / 'at1_hd_textures.cpp').read_text(),
                         'const OverrideSource *OverrideResolver::resolve(')
        (Path(out) / 'shader_startup_gpu.inc').write_text(
            production.replace(scratch, scratch_stub, 1).replace(dxc,
                'static std::string find_dxc() { return std::getenv("AT1_FAKE_DXC") ? "fake-dxcompiler.dll" : ""; }', 1)
            + '\nnamespace at1::hd {\n' + resolver + '\n}\n')
        cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
               '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
               '-I' + str(PROJECT / 'native'), '-I' + str(RUNTIME / 'engine/include'),
               '-I' + str(Path(out)), '-I' + str(gpu.parent),
               '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/shader_startup_cpu.cpp'),
               '-o', str(cls.binary)]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
        if proc.returncode:
            raise RuntimeError('CPU harness compilation failed:\n' + proc.stdout + proc.stderr)
        source = Path(out) / 'graphics-startup-integration.cpp'
        source.write_text(integration_source())
        cls.integration = Path(out) / 'graphics-startup-integration'
        proc = subprocess.run([*cmd[:-3], str(source), '-o', str(cls.integration)],
                              capture_output=True, text=True, timeout=180)
        if proc.returncode:
            raise RuntimeError('CPU integration compilation failed:\n' + proc.stdout + proc.stderr)

    def run_case(self, *args):
        return subprocess.run([str(self.binary), *args], capture_output=True, text=True, timeout=20)

    def test_native_target_initialization_and_required_gpu_failure(self):
        for mode in ('native', 'retired-env', 'wm-failure', 'unsupported', 'gpu-failure', 'headless'):
            with self.subTest(mode=mode):
                proc = subprocess.run([str(self.integration), mode], capture_output=True,
                                      text=True, timeout=20)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('graphics startup integration CPU: PASS', proc.stdout)
                print(proc.stdout.strip())

    def test_synchronous_production_init_returns_to_launcher_and_joins_failed_shader_work(self):
        for failure in ('render', 'unavailable', 'capacity', 'drawable', 'buffer', 'hd', 'module',
                        'source-validation', 'source-oom', 'two-scoped-errors', 'success', 'dxc-default',
                        'authored-material', 'pair-validation', 'blocked-scene-boundary', 'allowed-scene-boundary'):
            with self.subTest(failure=failure):
                proc = self.run_case('init-' + failure)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('production initialization returned to launcher: PASS', proc.stdout)
                if failure == 'two-scoped-errors':
                    self.assertEqual(proc.stderr.count('scoped compilation failure with non-null handle'), 2)
                if failure in ('pair-validation', 'source-validation', 'source-oom'):
                    self.assertEqual(proc.stderr.count('scoped compilation failure with non-null handle'), 1)
                if failure == 'blocked-scene-boundary':
                    self.assertIn('initial drawable 4096x2304 at 200% exceeds native scene GPU limits', proc.stderr)

    def test_native_density_and_gs_compatibility_grid_are_independent(self):
        for mode in ('100', '125', '125-classic', 'headless-default', 'headless-4', 'headless-invalid'):
            with self.subTest(mode=mode):
                proc = self.run_case('density-' + mode)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                if not mode.startswith('headless-'):
                    self.assertIn('[video] GS compatibility grid 1x (canonical)', proc.stderr)
                    self.assertIn('[video] native PC scene: render ', proc.stderr)
                    self.assertIn('source-memory scanout import: 640x448 distinct samples -> 1918x1439 fitted output', proc.stderr)
                    self.assertIn('source-memory scanout import: 640x224 distinct samples/field -> 1918x1439 fitted output', proc.stderr)
                else:
                    if mode != 'headless-invalid':
                        self.assertIn('[video] native PC scene: render 125%, fitted 640x360, raster target 800x450', proc.stderr)
                    if mode == 'headless-4':
                        self.assertIn('GS compatibility grid 4x (headless PS2_SCALE)', proc.stderr)
                    if mode == 'headless-invalid':
                        self.assertIn('headless PS2_SCALE must be an integer in 1..6', proc.stderr)

    def test_production_selection_cleanup_and_features(self):
        proc = self.run_case()
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('shader startup CPU: PASS', proc.stdout)
        self.assertIn('startup-first Windows default', proc.stderr)
        self.assertIn('no FXC/DXC', proc.stderr)
        print(proc.stdout.strip())

    def assert_refusal(self, mode, diagnostic):
        proc = self.run_case(mode)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn(diagnostic, proc.stderr)
        self.assertNotIn('graphics API:', proc.stderr)
        return proc

    def test_invalid_backend_refused(self):
        proc = self.assert_refusal('invalid', 'invalid PS2_GPU_BACKEND=vulakn')
        self.assertIn('startup refusal returned to caller', proc.stderr)

    def test_explicit_unavailable_backend_has_no_software_or_other_api_fallback(self):
        proc = self.run_case('unavailable')
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('requested PS2_GPU_BACKEND=Vulkan is unavailable', proc.stderr)
        self.assertNotIn('Direct3D', proc.stderr)
        self.assertIn('startup refusal returned to caller', proc.stderr)

    def test_explicit_surface_incompatibility_refuses_before_device_and_cleans_up(self):
        for mode in ('surface-unavailable', 'surface-empty-caps'):
            with self.subTest(mode=mode):
                proc = self.run_case(mode)
                self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                self.assertIn('requested PS2_GPU_BACKEND=Vulkan is unavailable', proc.stderr)
                self.assertIn('forced surface refusal cleanup: PASS', proc.stderr)
                self.assertNotIn('Direct3D', proc.stderr)
                self.assertNotIn('graphics API:', proc.stderr)
                self.assertIn('startup refusal returned to caller', proc.stderr)

    def test_late_surface_attach_failure_returns_to_host(self):
        proc = self.run_case('surface-late-failure')
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('surface incompatible', proc.stderr)
        self.assertIn('startup refusal returned to caller', proc.stderr)

    def test_explicit_backend_does_not_silently_accept_software_adapter(self):
        self.assert_refusal('software-only', 'requested PS2_GPU_BACKEND=Vulkan is unavailable')

    def test_missing_required_source_conversion_refuses_renderer(self):
        proc = self.run_case('init-source-null')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('production initialization returned to launcher: PASS', proc.stdout)
        self.assertIn('required source conversion upload failed', proc.stderr)

    def test_uncaptured_validation_error_is_fatal(self):
        proc = self.assert_refusal('uncaptured-error', 'injected validation error')
        self.assertNotIn('shader startup CPU: FAIL', proc.stderr)
        self.assertNotIn('startup refusal returned to caller', proc.stderr)


if __name__ == '__main__':
    unittest.main()

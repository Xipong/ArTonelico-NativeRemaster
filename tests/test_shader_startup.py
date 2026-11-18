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

    init = between(gs, 'static void init_for_window(', 'void render_reset() {')
    attach = between(gs, 'bool attach_window(int kind,', 'void resize_window(')
    host_attach = between(host, 'bool attach_gpu() {', 'std::uint8_t axis(')
    prefix = host.split('int run_window(const std::function<int()> &emulate) {', 1)[1].split('    if (!g_gpu_present && !create_renderer())', 1)[0]
    wrappers = '\n'.join(line for line in system.splitlines()
                         if line.startswith(('bool attach_window(const WindowTarget &', 'void init_graphics()')))
    return r'''
#include "gs/gpu/gpu.hpp"
#include "gs/external.hpp"
#include "ps2/native_video.hpp"
#include "ps2/os.hpp"
#include "at1_native_ui.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace fake {
int checks = 0, tables = 0, inits = 0, attaches = 0, validations = 0, opens = 0;
bool external = false, wm_ok = true, expect_target = true, gpu_ready = true;
int subsystem = 1;
void *hinstance = reinterpret_cast<void *>(10), *hwnd = reinterpret_cast<void *>(11);
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
}
namespace at1::native_packets {
void reset() { throw std::runtime_error("startup must register, not execute, the packet reset callback"); }
}
namespace ps2 {
Options g_options;
bool external_gs_selected() { return fake::external; }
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
bool consume_native_packet(std::uint64_t, std::span<const std::uint8_t, 80>) {
    throw std::runtime_error("startup must register, not execute, the packet callback");
}
bool submit_native_ui(const ::at1::native_ui::Canvas &) {
    throw std::runtime_error("startup must register, not execute, the canvas callback");
}
namespace external {
bool selected() { return fake::external; }
void validate() { ++fake::validations; }
void open(void *hwnd, std::uint32_t w, std::uint32_t h, int scale, bool) {
    fake::check(fake::validations == 1, "external GS opened before validation");
    fake::check(hwnd == fake::hwnd && w == 1920 && h == 1080 && scale == 1, "external HWND/dimensions changed");
    ++fake::opens;
}
}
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
    fake::check(fake::inits == 0 && fake::validations == 0, "graphics started before host target discovery");
    info->subsystem = fake::subsystem;
    info->info.win = {fake::hinstance, fake::hwnd};
    return fake::wm_ok;
}
void SDL_GetWindowSizeInPixels(void *, int *w, int *h) { *w = 1920; *h = 1080; }
const char *SDL_GetError() { return "fake WMInfo unavailable"; }
void *g_window = reinterpret_cast<void *>(1);
bool g_gpu_present = false;
struct { struct { unsigned render_percent = 0; } boot; } g_settings;
''' + host_attach + '\nint host_startup() {\n' + prefix + r'''
    (void)want_native_snapshot;
    return 0;
}
int main(int argc, char **argv) {
    using fake::check;
    try {
        if (argc != 2) return 3;
        for (const char *key : {"PS2_SDL_RENDERER", "PS2_GS", "PS2_SCALE"}) unsetenv(key);
        const std::string mode = argv[1];
        if (mode == "sdl") { setenv("PS2_SDL_RENDERER", "software", 1); fake::expect_target = false; }
        else if (mode == "wm-failure") { fake::wm_ok = false; fake::expect_target = false; }
        else if (mode == "unsupported") { fake::subsystem = 99; fake::expect_target = false; }
        else if (mode == "mirror") { setenv("PS2_GS", "both", 1); fake::expect_target = false; }
        else if (mode == "software") { setenv("PS2_GS", "software", 1); fake::expect_target = false; }
        else if (mode == "gpu-failure") fake::gpu_ready = false;
        else if (mode == "external") fake::external = true;
        else if (mode == "headless") fake::expect_target = false;
        else if (mode != "native") return 3;
        if (mode == "headless") ps2::init_graphics();
        else check(host_startup() == 0, "host startup returned early");
        ps2::init_graphics(); ps2::gs::init(); // repeated/lazy calls must be inert
        if (fake::external) {
            check(fake::validations == 1 && fake::opens == 1 && g_gpu_present, "external startup ownership changed");
            check(fake::tables == 0 && fake::inits == 0 && fake::attaches == 0, "external GS started competing native graphics");
        } else {
            check(fake::tables == 1, "raster tables not built exactly once");
            check(fake::inits == (mode == "software" ? 0 : 1), "GPU was not initialized exactly once");
            const bool presented = mode == "native";
            check(g_gpu_present == presented && fake::attaches == int(presented), "host attach/readback route changed");
        }
        const bool native_ink = !fake::external && fake::gpu_ready && mode != "software" && mode != "mirror";
        check(::at1::native_ui::submitter.load() == (native_ink ? ps2::gs::submit_native_ui : nullptr),
              "native canvas callback registration does not follow successful primary GPU startup");
        check(::at1::native_ui::rasterizer.load() == (native_ink ? ps2::at1_system_menu::rasterize_pc_glyph : nullptr),
              "native font callback registration does not follow successful primary GPU startup");
        check(::at1::native_ui::packet_consumer::consume.load() == (native_ink ? ps2::gs::consume_native_packet : nullptr),
              "native packet callback registration does not follow successful primary GPU startup");
        check(::at1::native_ui::packet_consumer::invalidate_claims.load() == (native_ink ? ::at1::native_packets::reset : nullptr),
              "native packet reset registration does not follow successful primary GPU startup");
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
        cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
               '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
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

    def test_host_target_initialization_once_and_external_validation_order(self):
        for mode in ('native', 'sdl', 'wm-failure', 'unsupported', 'mirror',
                     'software', 'gpu-failure', 'headless', 'external'):
            with self.subTest(mode=mode):
                proc = subprocess.run([str(self.integration), mode], capture_output=True,
                                      text=True, timeout=20)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('graphics startup integration CPU: PASS', proc.stdout)
                print(proc.stdout.strip())

    def test_production_selection_cleanup_features_and_mip_routes(self):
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

    def test_invalid_backend_refused(self):
        self.assert_refusal('invalid', 'invalid PS2_GPU_BACKEND=vulakn')

    def test_explicit_unavailable_backend_has_no_software_or_other_api_fallback(self):
        proc = self.run_case('unavailable')
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('refusing another API or software GS', proc.stderr)
        self.assertNotIn('Direct3D', proc.stderr)

    def test_explicit_surface_incompatibility_refuses_before_device_and_cleans_up(self):
        for mode in ('surface-unavailable', 'surface-empty-caps'):
            with self.subTest(mode=mode):
                proc = self.run_case(mode)
                self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                self.assertIn('refusing another API or software GS', proc.stderr)
                self.assertIn('forced surface refusal cleanup: PASS', proc.stderr)
                self.assertNotIn('Direct3D', proc.stderr)
                self.assertNotIn('graphics API:', proc.stderr)

    def test_explicit_backend_never_silently_enters_sdl_on_late_attach_failure(self):
        proc = self.run_case('surface-late-failure')
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('refusing SDL/software fallback', proc.stderr)

    def test_explicit_backend_does_not_silently_accept_software_adapter(self):
        self.assert_refusal('software-only', 'refusing another API or software GS')

    def test_missing_mipmap_is_not_plain_pipeline_fallback(self):
        self.assert_refusal('mip-missing', 'refusing to ignore requested levels')

    def test_uncaptured_validation_error_is_fatal(self):
        self.assert_refusal('uncaptured-error', 'injected validation error')


if __name__ == '__main__':
    unittest.main()

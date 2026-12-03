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
import tempfile

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'native/hal'))


def integration_source() -> str:
    """Compile the real host startup prefix/attach and GS/system seams only.

    SDL and GPU are inert CPU fixtures. The complete gpu.cpp gets its separate
    fake-C-API executable below; this checks target plumbing and init ownership.
    """
    gs = (RUNTIME / 'runtime/src/render/renderer.cpp').read_text()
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
#include "render/gpu/gpu.hpp"
#include "at1_geometry.hpp"
#include "at1_screen_source.hpp"
#include "ps2/native_video.hpp"
#include "ps2/cpu.hpp"
#include "ps2/os.hpp"
#include "at1_native_ui.hpp"
#include "at1_window_ui.hpp"
#include "at1_hud_source.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_native_capture_source.hpp"
#include "at1_surface_resources.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace fake {
int checks = 0, tables = 0, inits = 0, attaches = 0;
bool wm_ok = true, expect_target = true, gpu_ready = true, actions_allowed = false;
std::vector<std::string> events;
int subsystem = 1;
void *hinstance = reinterpret_cast<void *>(10), *hwnd = reinterpret_cast<void *>(11);
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
void action(const char *name) { check(actions_allowed,"startup executed an unrequested rendering action");events.emplace_back(name); }
}
namespace ps2 {
Options g_options;
std::uint64_t frame_count() { return 77; }
std::uint64_t frames_run() { return frame_count(); }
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
bool rasterize_pc_glyph(char32_t ch, ::at1::native_ui::Glyph &out) {
    fake::action("glyph");fake::check(ch==U'Ж',"glyph input lost at startup boundary");
    out.advance=19;out.alpha4[0]=0x6f;return true;
}
}
namespace ps2::renderer {
bool submit_source_image(Cpu &,unsigned,const at1_tim2_transfer::Upload &) { throw std::runtime_error("unexpected startup image publication"); }
void retire_source_images(Cpu &,std::uint64_t) { throw std::runtime_error("unexpected startup image retirement"); }
bool submit_surface_image(Cpu &,const at1_backdrop_source::SurfaceImage &) { throw std::runtime_error("unexpected startup surface publication"); }
bool submit_native_surface(const ::at1::surface_resources::Turn &) {throw std::runtime_error("unexpected startup offscreen publication");}
bool submit_native_display(const ::at1::display_resources::Turn &) { throw std::runtime_error("unexpected startup display publication"); }
::at1::display_resources::CapturedTiles capture_native_color(const ::at1::display_resources::CaptureSpan &) { throw std::runtime_error("unexpected startup surface capture"); }
bool submit_screen(Cpu &,const screen_source::Draw &) {throw std::runtime_error("unexpected screen draw during startup");}
bool submit_screen_material(Cpu &,const scene_source::WorldMaterial &) {throw std::runtime_error("unexpected screen material during startup");}
bool submit_native_ui(::at1::native_ui::Canvas canvas) {
    fake::action("canvas");fake::check(canvas.x==17 && canvas.rgba==std::vector<std::uint32_t>{0x81234567},"canvas payload changed");return true;
}
bool submit_window_ui(::at1::window_ui::Canvas canvas) {
    fake::action("window");fake::check(canvas.frame==97 && canvas.owner_epoch==11,"window payload changed");return true;
}
bool submit_dialogue(::at1::dialogue_scene::Edge, const ::at1::dialogue_scene::Ticket &) {
    throw std::runtime_error("startup must register, not execute, the dialogue callback");
}
bool submit_battle_numbers(const ::at1::battle_numbers::Draw &draw) {
    fake::action("battle");fake::check(draw.frame==97 && draw.texture.image.object==19,"battle number payload changed");return true;
}
bool submit_world_geometry(Cpu &cpu,unsigned depth,const scene_source::WorldDraw &draw) {
    fake::action("world");fake::check(cpu.pc==0x1234 && depth==7 && draw.resource==71,"world source changed");return true;
}
bool submit_world_batch(Cpu &,unsigned,std::vector<scene_source::WorldDraw> &&) {
    throw std::runtime_error("startup must register, not execute, the World batch callback");
}
bool submit_world_retained(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldBatchLease> &,
                           const scene_source::Camera &,std::uint64_t) {
    throw std::runtime_error("startup must register, not execute, the retained World callback");
}
bool submit_world_placement(Cpu &,unsigned,const std::shared_ptr<const scene_source::WorldDraw> &,
                            const std::shared_ptr<const scene_source::Camera> &,bool) {
    throw std::runtime_error("startup must register, not execute, the field placement callback");
}
bool submit_world_placement_batch(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &,
                                  const std::shared_ptr<const scene_source::Camera> &,std::uint64_t) {
    throw std::runtime_error("startup must register, not execute, the placement batch callback");
}
bool submit_world_room(Cpu &,const std::shared_ptr<const at1_geometry::WorldRoomRoster> &,
                        const std::shared_ptr<const scene_source::Camera> &,unsigned,unsigned,
                        const scene_source::WorldRoomView &) {
    throw std::runtime_error("startup must register, not execute, the room placement callback");
}
bool submit_world_actor(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &,
                        const std::shared_ptr<const scene_source::Camera> &,std::uint64_t,
                        const scene_source::WorldActorPose &) {
    throw std::runtime_error("startup must register, not execute, the actor pose callback");
}
bool submit_world_ordered_part(Cpu &,unsigned,const std::shared_ptr<const scene_source::WorldDraw> &,
                               const std::shared_ptr<const scene_source::Camera> &,std::uint64_t) {
    throw std::runtime_error("startup must register, not execute, the ordered actor part callback");
}
void finish_field_placements() {
    throw std::runtime_error("startup must register, not execute, the field placement finish callback");
}
bool submit_world_material(Cpu &cpu,unsigned depth,const scene_source::WorldMaterial &tail) {
    fake::action("material");fake::check(cpu.pc==0x1234 && depth==7 && tail.values.fog_color_value==9,"world material changed");return true;
}
void retire_world_geometry(std::uint32_t start,unsigned bytes) {
    fake::action("retire");fake::check(start==0x5678 && bytes==37,"geometry retirement range changed");
}
bool prepare_world_uv(Cpu &,unsigned depth,const std::shared_ptr<scene_source::WorldUvValue> &value) {
    fake::action("uv-prepare");return depth==7 && value && value->frame==97;
}
bool resolve_world_uv(std::span<const std::shared_ptr<scene_source::WorldUvValue>> values,
                      std::span<std::array<std::uint32_t,2>> out) {
    fake::action("uv-resolve");fake::check(values.size()==1 && out.size()==1 && values.front()->frame==97,"UV source changed");
    out.front()={13,29};return true;
}
bool prepare_world_geometry(const scene_source::WorldMeshResource &mesh) {
    fake::action("mesh");return mesh.resource==71 && mesh.lifetime==23;
}
bool prepare_world_geometry_batch(at1_geometry::WorldMeshBatch &&meshes) {
    fake::action("mesh-batch");return meshes.size()==2 && meshes[0].resource==71 && meshes[1].lifetime==23;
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
    fake::check(fake::inits>0,"attach preceded renderer initialization");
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
            const auto initialized=std::pair{fake::tables,fake::inits};
            ps2::init_graphics();ps2::renderer::init();
            check(std::pair{fake::tables,fake::inits}==initialized,"repeated init recreated the renderer");
            check(g_gpu_present == !headless && fake::attaches == int(!headless), "native target attach contract changed");
        } else {
            check(!g_gpu_present && fake::attaches == 0, "failed startup retained a presentation route");
            check(fake::inits == int(mode == "gpu-failure"), "unusable native window initialized a renderer");
        }
        const bool native_ink = !refused;
        namespace world = ps2::at1_geometry;
        check(bool(world::world_submit.load())==native_ink && bool(world::world_material.load())==native_ink &&
              bool(world::world_batch_submit.load())==native_ink && bool(world::world_placement_batch_submit.load())==native_ink &&
              bool(world::world_retained_submit.load())==native_ink &&
              bool(world::world_actor_submit.load())==native_ink &&
              bool(world::world_ordered_part_submit.load())==native_ink &&
              bool(world::world_retire.load())==native_ink && bool(world::world_uv_prepare.load())==native_ink &&
              bool(world::world_uv_resolve.load())==native_ink && bool(world::world_mesh_prepare.load())==native_ink &&
              bool(world::world_mesh_prepare_batch.load())==native_ink &&
              bool(ps2::at1_tim2_transfer::submit.load())==native_ink &&
              bool(ps2::at1_tim2_transfer::retire.load())==native_ink &&
              bool(ps2::at1_backdrop_source::surface_submit.load())==native_ink &&
              bool(::at1::display_resources::consumer.load())==native_ink &&
              bool(ps2::at1_native_capture_source::capture.load())==native_ink &&
              ::at1::native_ui::available()==native_ink && ::at1::window_ui::available()==native_ink &&
              bool(::at1::battle_numbers::submitter.load())==native_ink &&
              bool(ps2::screen_source::submit.load())==native_ink &&
              bool(ps2::screen_source::submit_material.load())==native_ink,
              "renderer actions did not follow startup readiness");
        fake::actions_allowed=true;
        if(native_ink) {
            ps2::Cpu cpu{};cpu.pc=0x1234;
            ps2::scene_source::WorldDraw draw{};draw.resource=71;
            ps2::scene_source::WorldMaterial material{};material.values.fog_color_value=9;
            check(world::world_submit.load()(cpu,7,draw),"registered world draw failed");
            check(world::world_material.load()(cpu,7,material),"registered material draw failed");
            world::world_retire.load()(0x5678,37);
            auto uv=std::make_shared<ps2::scene_source::WorldUvValue>();uv->frame=97;
            check(world::world_uv_prepare.load()(cpu,7,uv),"registered UV preparation failed");
            std::array<std::shared_ptr<ps2::scene_source::WorldUvValue>,1> inputs{uv};
            std::array<std::array<std::uint32_t,2>,1> outputs{};
            check(world::world_uv_resolve.load()(inputs,outputs) && outputs[0]==std::array<std::uint32_t,2>{13,29},"UV result lost");
            ps2::scene_source::WorldMeshResource mesh;mesh.resource=71;mesh.lifetime=23;
            check(world::world_mesh_prepare.load()(mesh),"registered mesh preparation failed");
            check(world::world_mesh_prepare_batch.load()({mesh,mesh}),"registered mesh batch preparation failed");
            ::at1::native_ui::Canvas canvas;canvas.x=17;canvas.width=canvas.height=1;canvas.rgba={0x81234567};
            check(::at1::native_ui::submitter.load()(std::move(canvas)),"registered canvas submission failed");
            ::at1::native_ui::Glyph glyph;
            check(::at1::native_ui::rasterizer.load()(U'Ж',glyph) && glyph.advance==19 && glyph.alpha4[0]==0x6f,"rasterized glyph lost");
            ::at1::window_ui::Canvas window;window.frame=97;window.owner_epoch=11;
            check(::at1::window_ui::submitter.load()(std::move(window)),"registered window submission failed");
            ::at1::battle_numbers::Draw number;number.frame=97;number.texture.image.object=19;
            check(::at1::battle_numbers::submitter.load()(number),"registered battle number submission failed");
            check(fake::events==std::vector<std::string>{"world","material","retire","uv-prepare","uv-resolve","mesh","mesh-batch","canvas","glyph","window","battle"},
                  "requested startup actions were dropped, reordered or duplicated");
        } else check(fake::events.empty(),"refused startup executed renderer actions");
        check(::at1::hud_source::source_frame() == (native_ink ? 78 : 0),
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
        cls.temporary = tempfile.TemporaryDirectory(prefix='shader-startup-')
        cls.addClassCleanup(cls.temporary.cleanup)
        out = os.environ.get('AGENT_OUT_DIR', cls.temporary.name)
        Path(out).mkdir(parents=True,exist_ok=True)
        cls.binary = Path(out) / 'shader-startup-cpu'
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_SHADER_STARTUP_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        from cpp_source import scope
        gpu = RUNTIME / 'runtime/src/render/gpu/gpu.cpp'
        production = gpu.read_text()
        # Model only discovery of a side-by-side Windows compiler DLL. Backend
        # selection, descriptor configuration, and scheduling still use gpu.cpp.
        dxc = scope(production, 'static std::string find_dxc()')
        # Startup registers a source lookup callback that retains the resolver.
        # Link its exact production body; Consumer startup failure injection stays
        # in the fixture, so linking the full Consumer translation unit would clash.
        resolver = scope((gpu.parent / 'at1_hd_textures.cpp').read_text(),
                         'const OverrideSource *OverrideResolver::resolve(')
        (Path(out) / 'shader_startup_gpu.inc').write_text(
            production.replace(dxc,
                'static std::string find_dxc() { return std::getenv("AT1_FAKE_DXC") ? "fake-dxcompiler.dll" : ""; }', 1)
            + '\nnamespace at1::hd {\n' + resolver + '\n}\n')
        cmd = [*shlex.split(os.environ.get('CXX', 'g++')), *flags,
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
                        'canvas-null', 'success', 'dxc-default',
                        'authored-material', 'blocked-scene-boundary', 'allowed-scene-boundary'):
            with self.subTest(failure=failure):
                proc = self.run_case('init-' + failure)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('production initialization returned to launcher: PASS', proc.stdout)
                if failure == 'blocked-scene-boundary':
                    self.assertIn('initial drawable 4096x2304 at 200% exceeds native scene GPU limits', proc.stderr)

    def test_native_density_controls_draw_extent(self):
        for mode in ('100', '125', '125-classic', 'headless-default', 'headless-4', 'headless-invalid'):
            with self.subTest(mode=mode):
                proc = self.run_case('density-' + mode)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                if mode != 'headless-invalid':
                    self.assertIn('[video] native PC scene: render ', proc.stderr)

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

    def test_missing_required_native_canvas_refuses_renderer(self):
        proc = self.run_case('init-canvas-null')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('production initialization returned to launcher: PASS', proc.stdout)

    def test_terminal_device_loss_from_driver_thread_stops_native_work(self):
        for mode in ('device-loss', 'device-loss-configure'):
            with self.subTest(mode=mode):
                result = self.run_case(mode)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn('device lost reason=', result.stderr)
                self.assertIn('terminal device loss: refusing further native GPU work', result.stderr)
                self.assertNotIn('terminal device loss returned to caller', result.stderr)

    def test_uncaptured_validation_error_is_fatal(self):
        proc = self.assert_refusal('uncaptured-error', 'injected validation error')
        self.assertNotIn('shader startup CPU: FAIL', proc.stderr)
        self.assertNotIn('startup refusal returned to caller', proc.stderr)


if __name__ == '__main__':
    unittest.main()

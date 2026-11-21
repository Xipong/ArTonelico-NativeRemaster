"""Portable tests of the actual host boundary; no game, SDL, GPU or Wine."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HostPresentation(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='host-presentation-', dir=os.environ.get('AGENT_RUN_DIR'))
        cls.out = Path(cls.temp.name)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        if not compiler:
            raise RuntimeError('a C++20 compiler is required')
        cls.binary = cls.out / 'presentation-cpu'
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                  '-I' + str(ROOT / 'native'),
                                  '-I' + str(ROOT / 'upstream/runtime/host'),
                                  str(ROOT / 'tests/host_presentation_cpu.cpp'),
                                  '-o', str(cls.binary)], check=True, timeout=120)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_real_boundary_and_persistent_settings(self):
        result = subprocess.run([str(self.binary), str(self.out)], text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS', result.stdout)

    def test_threaded_owner_wiring_and_capture_exclusion(self):
        # Structural integration guard; the Win32 runner separately EXECUTES
        # these exact owner functions with real SDL visibility and controlled
        # WGPU outcomes; GPU tests cover submission and ACK separately.
        source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('g_scheduled_gpu = threads;', source)
        self.assertIn('ps2::gs::gpu::set_scheduled_presentation(g_scheduled_gpu);', source)
        self.assertIn('if (g_scheduled_gpu) return;', source)
        self.assertIn('g_menu_redraw && !g_scheduled_gpu', source)
        self.assertIn('ps2::gs::gpu::suspend_presentation();', source)
        self.assertIn('ps2::gs::gpu::set_scheduled_presentation(false);', source)
        self.assertIn('&& ps2::g_options.frames_dir.empty()', source)
        loop = source.split('    while (!done.load()) {', 1)[1].split('    emulation.join();', 1)[0]
        self.assertEqual(loop.count('service_gpu_presentation();'), 1)
        self.assertIn('host_presentation::boundary.work_budget_ms(8.0)', loop)
        self.assertIn('const int timeout = presentation_wait_timeout();', loop)
        self.assertIn('const bool capture_held = capture_holds_source();', loop)
        self.assertIn('const bool idle = capture_held || ps2::render_pending', loop)
        self.assertIn('if (capture_holds_source()) std::this_thread::sleep_for', loop)
        self.assertNotIn('continue;', loop)  # instrumentation must not bypass pump
        callback = source.split('void on_vblank() {', 1)[1].split('void hold_for_menu()', 1)[0]
        self.assertNotIn('service_gpu_presentation();', callback)
        self.assertIn('present();\n    pace();', callback)

    def test_exact_capture_barrier_and_final_queue_drain(self):
        host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('!ps2::os::env("PS2_GPU_SCENE_AUDIT").empty()',host)
        self.assertIn('if (drain_diagnostic_sources) ps2::drain_vu_thread();',host)
        ending=host.split('    emulation.join();',1)[1].split('    if (!write_closing_native_snapshot()',1)[0]
        self.assertIn('if (drain_diagnostic_sources)',ending)
        self.assertIn('poll();',ending)
        self.assertIn('service_gpu_presentation();',ending)
        self.assertIn('if (state == ps2::Rendered::idle && !capture_held) break;',ending)
        self.assertNotIn('post_present();',ending)
        gs=(ROOT/'upstream/runtime/runtime/src/gs/gs.cpp').read_text()
        owner=gs.split('Rendered render_pending(',1)[1]
        self.assertLess(owner.index('gpu::capture_source_pending()'),owner.index('queue::render().peek'))

    def test_final_capture_drain_executes_real_host_loop(self):
        from run_isolated_replay_linux import scope
        host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
        final_loop=scope(host,'if (drain_diagnostic_sources) {')
        source=r'''
#include <cassert>
#include <chrono>
#include <functional>
#include <thread>
#include <vector>
bool want_present_capture=true,drain_diagnostic_sources=true,held=false,hidden=false;
int polls=0,serviced=0,consumed=0,captures=0,attempts=0;
const std::function<void()> no_readback;
namespace ps2 {
enum class Rendered { idle,busy,presented };
Rendered render_pending(bool,const std::function<void()>&,const std::function<void()>&,double) {
    assert(!held); // no later source can consume the selected picture's fields
    if(consumed==2)return Rendered::idle;
    if(++consumed==2&&want_present_capture)held=true;
    return Rendered::presented;
}
}
void poll(){assert(++polls<20);}
bool capture_holds_source(){return held;}
int presentation_wait_timeout(){return 0;}
void service_gpu_presentation(){
    ++serviced;
    if(hidden){held=false;return;}
    if(held&&++attempts==3){++captures;held=false;}
}
void drain(){
''' + final_loop + r'''
}
int main(){
    // Two already queued pictures; only the last is requested. A separate
    // future request has no source, so there is no hold for it and no new tick.
    drain();
    assert(consumed==2&&captures==1&&attempts==3&&polls>=4&&!held);
    polls=serviced=consumed=captures=attempts=0;hidden=true;
    drain();assert(consumed==2&&captures==0&&!held);
    polls=serviced=consumed=0;hidden=false;want_present_capture=false;
    drain();assert(consumed==2&&captures==0&&!held); // audit only, no image readback
    polls=serviced=consumed=0;drain_diagnostic_sources=false;
    drain();assert(!polls&&!serviced&&!consumed);
}
'''
        unit=self.out/'host-capture-drain.cpp';unit.write_text(source)
        binary=self.out/'host-capture-drain'
        compiler=shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        result=subprocess.run(compiler+['-std=c++20','-Wall','-Wextra','-Werror','-pthread',str(unit),'-o',str(binary)],
                              capture_output=True,text=True,timeout=90)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        run=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
        self.assertEqual(run.returncode,0,run.stdout+run.stderr)

    def test_exact_capture_fences_an_empty_vu_input(self):
        from run_isolated_replay_linux import scope
        system=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
        drain=scope(system,'void drain_vu_thread() {')
        source=r'''
#include "ps2/os.hpp"
#include <cassert>
namespace ps2 {
namespace gs::queue {
enum class Role { Emulation,Vu,Render };
Role current=Role::Emulation;
bool active=true;
struct Ring { bool input_empty=true; bool empty()const{return input_empty;} } input;
Role role(){return current;}
bool vu_active(){return active;}
Ring& vu(){return input;}
}
int fences=0;
void sync_vu_thread(){++fences;}
''' + drain + r'''
}
int main(int argc,char **argv){
    assert(argc==2);const int mode=std::atoi(argv[1]);
    ps2::os::set_env("PS2_NATIVE_SNAPSHOT",mode==2?"raw.ppm":"");
    ps2::os::set_env("PS2_PRESENT_CAPTURE_FRAMES",mode==1?"42":"");
    ps2::drain_vu_thread();assert(ps2::fences==(mode?1:0));
    ps2::gs::queue::input.input_empty=false;
    ps2::drain_vu_thread();assert(ps2::fences==(mode?2:1));
    ps2::gs::queue::active=false;
    ps2::drain_vu_thread();assert(ps2::fences==(mode?2:1));
    ps2::gs::queue::active=true;ps2::gs::queue::current=ps2::gs::queue::Role::Render;
    ps2::drain_vu_thread();assert(ps2::fences==(mode?2:1));
}
'''
        unit=self.out/'capture-vu-fence.cpp';unit.write_text(source)
        binary=self.out/'capture-vu-fence'
        compiler=shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        result=subprocess.run(compiler+['-std=c++20','-Wall','-Wextra','-Werror',
                              '-I'+str(ROOT/'upstream/runtime/runtime/include'),str(unit),'-o',str(binary)],
                              capture_output=True,text=True,timeout=90)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        for mode in ('0','1','2'):
            run=subprocess.run([str(binary),mode],capture_output=True,text=True,timeout=10)
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)

    def test_gpu_reset_and_async_completion_seams(self):
        source = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
        reset = source.split('void reset_downloads(bool cancel_pending) {', 1)[1].split('\n}', 1)[0]
        self.assertIn('reset_presentation();', reset)  # hard/soft reset and load's existing seam
        self.assertIn('reset_downloads(true); // before direct queue writes', source)
        self.assertIn('j.present_frame = view ? frame : 0;', source)
        self.assertIn('require_presented(status, j.trace_route, j.present_frame);', source)
        self.assertIn('acknowledge_present(j.present_frame, true, j.window_receipts, j.source_viewport_matches);', source)
        self.assertIn('fail_lost_presentation();', source)
        self.assertIn('static_cast<int>(post::g_blit[5])', source)  # viewport and shader agree
        self.assertIn('g_picture.widescreen', source)

    def test_native_settings_share_refresh_aware_preset_owner(self):
        owner = ROOT / 'native/at1_player_settings.hpp'
        self.assertEqual(owner.read_bytes(), (ROOT / 'upstream/runtime/host/at1_player_settings.hpp').read_bytes())
        host = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('host_presentation::rates_for_display(at1_player_settings::presentation_rates,hz,g_settings.draft.fps)', host)
        self.assertIn('host_settings::cycle(g_settings.draft.fps,step,rates)', host)


if __name__ == '__main__':
    unittest.main()

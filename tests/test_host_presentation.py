"""Portable tests of the actual host boundary; no game, SDL, GPU or Wine."""
from pathlib import Path
import os
import re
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
        result = subprocess.run([str(self.binary), str(self.out)], text=True, capture_output=True, timeout=30,
                                env={**os.environ,'AT1_SOURCE_ACK_WINDOW':'200:201,202:202'})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS', result.stdout)
        ack = re.findall(r'^\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)$',result.stderr,re.M)
        self.assertEqual([int(frame) for frame,_ in ack],[200,202])
        self.assertLessEqual(int(ack[0][1]),int(ack[1][1]))

    def test_full_route_buffers_unique_presents_until_exit_and_marks_overflow(self):
        result = subprocess.run([str(self.binary), 'route'], text=True, capture_output=True,
                                timeout=30, env={**os.environ,'AT1_SOURCE_ACK_ROUTE':'1',
                                                 'AT1_SOURCE_ACK_WINDOW':'200:201'})
        self.assertEqual(result.returncode, 0, result.stderr[-1000:])
        lines = result.stderr.splitlines()
        self.assertEqual(lines[0],'[native-source-ack-route] begin')
        self.assertEqual(lines[-2:],['[native-source-ack-overflow]',
                                      '[native-source-ack-route] end records=36000'])
        acks = re.findall(r'^\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)$',
                          '\n'.join(lines[1:-2]), re.M)
        self.assertEqual(len(acks),len(lines) - 3)
        self.assertEqual([int(frame) for frame, _ in acks],list(range(8,36008)))
        stamps = [int(stamp) for _, stamp in acks]
        self.assertEqual(stamps,sorted(stamps))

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
        loop = source.split('> no_readback;\n    for (;;) {', 1)[1].split('    emulation.join();', 1)[0]
        self.assertLess(loop.index('const auto observed_wake=ps2::render_wake_ticket();'),
                        loop.index('if (done.load()) break;'))
        self.assertIn('ps2::wait_render_work(timeout,observed_wake);', loop)
        self.assertEqual(loop.count('service_gpu_presentation(idle);'), 1)
        self.assertIn('host_presentation::boundary.work_budget_ms(8.0)', loop)
        self.assertLess(loop.index('service_gpu_presentation(false);'), loop.index('ps2::render_pending(true,'))
        self.assertIn('const int timeout = presentation_wait_timeout();', loop)
        self.assertIn('const bool capture_held = capture_holds_source();', loop)
        self.assertIn('const bool idle = capture_held || ps2::render_pending', loop)
        self.assertIn('if (capture_holds_source()) std::this_thread::sleep_for', loop)
        self.assertNotIn('continue;', loop)  # instrumentation must not bypass pump
        callback = source.split('void on_vblank() {', 1)[1].split('void hold_for_menu()', 1)[0]
        self.assertNotIn('service_gpu_presentation();', callback)
        self.assertIn('present();\n    pace();', callback)

    def test_ready_game_picture_gets_a_turn_before_the_next_render_item(self):
        source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        pre = source.split('        // Once this source\'s simulation edge', 1)[1]
        call = pre[pre.index('        if (g_scheduled_gpu'):pre.index('            service_gpu_presentation(false);')]
        call += '            service_gpu_presentation(false);\n'
        cpp = r'''
#include <cassert>
bool g_scheduled_gpu=true, drain_diagnostic_sources=false, g_menu_redraw=false;
bool available=true, novel=true;
int interpolation=0, printed=0, unit=0, ack=0;
namespace ps2::gs::gpu {
bool scheduled_picture_available(){return available;}
bool scheduled_picture_needs_present(){return novel;}
}
namespace host_presentation { int interpolation_hz(){return interpolation;} }
void service_gpu_presentation(bool repeat){assert(!repeat);++printed;ack=++unit;}
void pass(){
''' + call + r'''
    ++unit; // effect of starting the next queue item
}
int main(){
    pass(); assert(printed==1 && ack==1 && unit==2);
    available=false;pass();available=true;
    novel=false;pass();novel=true;
    g_menu_redraw=true;pass();g_menu_redraw=false;
    drain_diagnostic_sources=true;pass();drain_diagnostic_sources=false;
    interpolation=240;pass();interpolation=0;
    g_scheduled_gpu=false;pass();
    assert(printed==1 && unit==8);
}
'''
        src = self.out / 'source_before_work.cpp'
        binary = self.out / 'source_before_work'
        src.write_text(cpp)
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True, timeout=10)

    def test_clock_edge_publishes_the_source_without_changing_diagnostic_order(self):
        host = (ROOT/'upstream/runtime/host/window.cpp').read_text()
        clock, callback = host.split('    const bool align_source_clock = ',1)[1].split(
            '    ps2::g_options.on_vblank = [align_source_clock, stage_on_edge=prepare_source_early] {\n',1)
        clock = clock.replace('#ifdef _WIN32', '#if AT1_TEST_WINDOWS')
        sample = callback.split('        hold_for_menu();',1)[0]
        source = r'''
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
std::string steps;
int elapsed=0;
bool unlimited,device_clock;
bool no_limit(){return unlimited;}
bool audio_paced(){return device_clock;}
void pace(){steps+='c';elapsed+=5;}
namespace ps2 {
    void post_present(){steps+='p';elapsed+=2;}
    unsigned frames_run(){return 40;}
    void wake_render_thread(){steps+='w';elapsed+=3;}
    namespace tail_trace {
        bool enabled=false;
        struct Range { unsigned first; };
        Range range(){return {enabled ? 40u : 0u};}
        bool includes(unsigned source){return enabled && source==40;}
        void event(const char *kind,unsigned source,unsigned,unsigned,
                   std::chrono::milliseconds begin,std::chrono::milliseconds end){
            assert(enabled && source==40);
            if (std::string(kind)=="ee-vblank") { assert(end-begin==std::chrono::milliseconds(2)); steps+='v'; }
            else {
                assert(std::string(kind)=="ee-source-edge");
                assert(begin==std::chrono::milliseconds(2) && end==std::chrono::milliseconds(7));
                steps+='e';
            }
        }
    }
}
namespace host_presentation {
    struct { void ee_vblank(){steps+='v';} } boundary;
    struct {
        unsigned held=0;
        void defer(unsigned source){assert(held==0 && source==40); held=source;steps+='h';}
        bool release(unsigned source){
            if (!source) {assert(held==0);return false;}
            assert(source==held);held=0;steps+='r';return true;
        }
    } source_edge;
}
struct WaitLog {
    struct Clock {
        using time_point=std::chrono::milliseconds;
        static auto now(){return time_point(elapsed);}
    };
    static double ms(std::chrono::milliseconds t){return (Clock::now()-t).count();}
};
void frame(bool g_scheduled_gpu,bool drain_diagnostic_sources){
    const bool align_source_clock = ''' + clock + '    const bool stage_on_edge=prepare_source_early;\n' + sample + r'''
    assert(sound_ms==5 && WaitLog::ms(t1)==(stage_on_edge ? 8 : align_source_clock ? 0 : 5));
    assert(t1-t0==std::chrono::milliseconds(2));
}
int main(){
    for (int mode=0;mode<16;++mode){
        const bool scheduled=mode&1, diagnostic=mode&2;
        unlimited=mode&4;device_clock=mode&8;
        for (bool trace:{false,true}){
            ps2::tail_trace::enabled=trace;
            steps.clear();elapsed=0;
            frame(scheduled,diagnostic);
            const bool staged=mode==1 && AT1_TEST_WINDOWS;
            const std::string base=staged ? "vhpcrw" : mode==1 ? "vcp" : "vpc";
            assert(steps==base+(trace ? staged ? "ve" : "v" : ""));
        }
    }
}
'''
        unit = self.out/'host-source-clock.cpp'
        unit.write_text(source)
        binary = self.out/'host-source-clock'
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        for policy in (0, 1):
            with self.subTest(windows=bool(policy)):
                subprocess.run(compiler+['-std=c++20','-Wall','-Wextra','-Werror',f'-DAT1_TEST_WINDOWS={policy}',
                                         str(unit),'-o',str(binary)],check=True,timeout=90)
                result = subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
                self.assertEqual(result.returncode,0,result.stdout+result.stderr)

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
        worker = source.split('void run(Job &j) {', 1)[1].split('\n}', 1)[0]
        self.assertLess(worker.index('require_presented(status, j.trace_route, j.present_frame);'),
                        worker.index('acknowledge_present(j.present_frame, true, j.window_receipts, j.source_viewport_matches);'))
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

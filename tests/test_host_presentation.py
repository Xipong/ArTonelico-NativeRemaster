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


def motion_slice(host):
    return 'struct WindowMotion' + host.split('struct WindowMotion', 1)[1].split('\n#endif', 1)[0]


def test_source_tick_publication_order():
    # Preserve the live EE/host boundary check from the retired packed replay
    # fixture. Increment the source before announcing it to the host, then
    # retire the VBlank through the hardware path.
    system = (ROOT / 'upstream/runtime/runtime/src/system.cpp').read_text()
    mark = system.index('g_options.on_vblank()')
    assert system.rindex('++g_frames', 0, mark) < mark < system.index('hw::vblank_start();', mark)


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

    def test_render_tail_preserves_timestamps_and_defers_io_across_owners(self):
        unit, binary = self.out/'route-tail.cpp', self.out/'route-tail'
        unit.write_text(r'''
#include "ps2/at1_tail_trace.hpp"
#include <chrono>
#include <thread>

int main() {
    namespace trace = ps2::tail_trace;
    trace::DeferEvents deferred;
    const trace::Clock::time_point begin{std::chrono::microseconds(31)};
    const trace::Clock::time_point end{std::chrono::microseconds(39)};
    trace::event("seal", 11, 2, 3, begin, end);
    const auto append = [&] {
        for (unsigned i = 0; i < trace::event_limit/2 + 1; ++i)
            trace::event("worker", 12, i, 0, begin, end);
    };
    std::thread worker(append);
    append();
    worker.join();
    std::fputs("[work finished]\n", stderr);
}
''')
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                   '-I' + str(ROOT/'upstream/runtime/runtime/include'),
                                   str(unit), '-o', str(binary)], check=True, timeout=30)
        result = subprocess.run([str(binary)], capture_output=True, text=True, check=True,
                                timeout=10, env={**os.environ, 'AT1_RENDER_TAIL_TRACE': '11:12'})
        lines = result.stderr.splitlines()
        self.assertEqual(lines[0], '[work finished]')
        self.assertEqual(lines[1], '[at1-tail] kind=seal frame=11 a=2 b=3 begin=31000 end=39000')
        self.assertEqual(len(lines), 8194)
        self.assertEqual(lines[-1], '[at1-tail] event limit reached')

    def test_threaded_owner_wiring_and_capture_exclusion(self):
        # Structural integration guard; the Win32 runner separately EXECUTES
        # these exact owner functions with real SDL visibility and controlled
        # WGPU outcomes; GPU tests cover submission and ACK separately.
        source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('g_scheduled_gpu = threads;', source)
        self.assertIn('ps2::gs::gpu::set_scheduled_presentation(g_scheduled_gpu,ps2::wake_render_thread);', source)
        self.assertIn('if (g_scheduled_gpu) return;', source)
        self.assertIn('g_menu_redraw && !g_scheduled_gpu', source)
        self.assertIn('ps2::gs::gpu::suspend_presentation();', source)
        self.assertIn('ps2::gs::gpu::set_scheduled_presentation(false);', source)
        self.assertIn('&& ps2::g_options.frames_dir.empty()', source)
        loop = source.split('> no_readback;', 1)[1].split('    emulation.join();', 1)[0]
        self.assertLess(loop.index('const auto observed_wake=ps2::render_wake_ticket();'),
                        loop.index('if (done.load()) break;'))
        self.assertIn('ps2::wait_render_work(timeout,observed_wake);', loop)
        self.assertEqual(loop.count('service_gpu_presentation(idle,'), 1)
        self.assertIn('host_presentation::boundary.work_budget_ms(8.0)', loop)
        self.assertLess(loop.index('service_gpu_presentation(false,'), loop.index('ps2::render_pending(true,'))
        self.assertIn('const int timeout = presentation_wait_timeout();', loop)
        self.assertIn('const bool capture_held = capture_holds_source();', loop)
        self.assertIn('const auto rendered = capture_held ? ps2::Rendered::idle : ps2::render_pending', loop)
        self.assertNotIn('midpoint_turn ? ps2::Rendered::idle', loop)
        self.assertIn('service_midpoint_before_native(', loop)
        self.assertIn('if (capture_holds_source()) std::this_thread::sleep_for', loop)
        self.assertNotIn('continue;', loop)  # instrumentation must not bypass pump
        callback = source.split('void on_vblank() {', 1)[1].split('void hold_for_menu()', 1)[0]
        self.assertNotIn('service_gpu_presentation();', callback)
        self.assertIn('present();\n    pace();', callback)

    def test_native_display_readback_refusal_clears_capture(self):
        from cpp_source import scope
        gpu = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
        display = scope(gpu, 'bool display(const DisplaySource &src,')
        fixture = r"""
#include <cassert>
#include <cstdint>
#include <vector>
struct DisplaySource { unsigned width, height; };
constexpr unsigned g_scale=1, g_scratch=4;
bool ready=true;
unsigned phase=0;
void flush_all() { assert(phase++==0); }
unsigned display_params(const DisplaySource &,unsigned mode) { assert(phase++==1 && !mode); return 19; }
void push_display(const DisplaySource &,unsigned param) { assert(phase++==2 && param==19); }
void submit() { assert(phase++==3); }
bool read_back(unsigned src,unsigned bytes,void *out) {
    assert(phase++==4 && src==g_scratch && bytes==24);
    if (!ready) return false;
    for (unsigned i=0;i<6;++i) static_cast<unsigned *>(out)[i]=i+1;
    return true;
}
""" + display + r"""
int main() {
    std::vector<std::uint32_t> pixels;
    std::uint32_t w=0,h=0;
    assert(display({3,2},pixels,w,h) && phase==5 && w==3 && h==2 && pixels.back()==6);
    ready=false;phase=0;
    assert(!display({3,2},pixels,w,h) && phase==5 && !w && !h && pixels.empty());
}
"""
        unit = self.out / 'native-display-readback.cpp'
        binary = self.out / 'native-display-readback'
        unit.write_text(fixture)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler + ['-std=c++20','-Wall','-Wextra','-Werror',str(unit),'-o',str(binary)],
                       check=True,timeout=30)
        subprocess.run([str(binary)],check=True,timeout=10)

    def test_close_clocked_original_uses_a_bounded_precise_timer_slice(self):
        from cpp_source import scope
        host = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        helper = scope(host, 'bool wait_for_original_deadline(')
        cpp = r'''
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
using namespace std::chrono_literals;
std::chrono::nanoseconds target{};
std::uint32_t ticket=9;
bool wake_during_lookup=false, waited_for_marker=false, precise_supported=true;
namespace host_presentation {
struct Clock {
    using duration=std::chrono::nanoseconds;
    using time_point=std::chrono::time_point<Clock,duration>;
    static time_point now(){return time_point{100ms};}
};
struct { bool active=true; bool original_clocked() const {return active;} } source_edge;
}
namespace hp = host_presentation;
hp::Clock::time_point deadline{};
namespace ps2 {
std::uint32_t render_wake_ticket(){return ticket;}
bool wait_render_deadline(hp::Clock::time_point at,std::uint32_t observed,bool held_marker) {
    assert(observed==ticket);
    target=at.time_since_epoch();waited_for_marker=held_marker;
    return precise_supported;
}
namespace gs::gpu {
hp::Clock::time_point scheduled_source_deadline() {
    if (wake_during_lookup) ++ticket;
    return deadline;
}
}
}
''' + helper + r'''
int main(){
    deadline=hp::Clock::now()+1500us;
    assert(wait_for_original_deadline(false,9) && target==101500us && !waited_for_marker);
    deadline=hp::Clock::now()+8ms;
    assert(!wait_for_original_deadline(false,9));
    assert(wait_for_original_deadline(true,9) && target==102ms && waited_for_marker);
    precise_supported=false;
    assert(!wait_for_original_deadline(true,9));
    precise_supported=true;
    deadline=hp::Clock::now();
    assert(!wait_for_original_deadline(true,9));
    deadline=hp::Clock::now()+1500us;
    assert(!wait_for_original_deadline(false,8));
    wake_during_lookup=true;
    assert(!wait_for_original_deadline(false,9) && ticket==10);
    hp::source_edge.active=false;
    assert(!wait_for_original_deadline(false,10) && ticket==10);
}
'''
        unit = self.out / 'clocked_source_wait.cpp'
        binary = self.out / 'clocked_source_wait'
        unit.write_text(cpp)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', str(unit), '-o', str(binary)],
                       check=True, timeout=120)
        subprocess.run([str(binary)], check=True, timeout=10)

    def test_ready_game_picture_gets_a_turn_before_the_next_render_item_at_any_motion_rate(self):
        source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        pre = source.split('        // Once this source\'s simulation edge', 1)[1]
        call = pre[pre.index('        if (g_scheduled_gpu'):pre.index('        if (g_scheduled_gpu && (g_menu_redraw')]
        cpp = r'''
#include "at1_player_settings.hpp"
#include "presentation.hpp"
#include <cassert>
#include <memory>
#include <string_view>
bool g_scheduled_gpu=true, drain_diagnostic_sources=false, g_menu_redraw=false;
bool available=true, novel=true;
bool trace_slow=false,trace_prior=false;
std::unique_ptr<int> present_trace;
std::string steps;
namespace ps2::gs::gpu {
bool scheduled_picture_available(){return available;}
bool scheduled_picture_needs_present(){return novel;}
}
void service_gpu_presentation(bool repeat,int *trace,bool pre){assert(!repeat&&!trace&&pre);steps+='P';}
void pass(std::string_view expected){
    steps.clear();
''' + call + r'''
    steps+='G'; // start the next GS queue item
    assert(steps==expected);
}
int main(){
    for (const int hz : at1_player_settings::interpolation_rates) {
        host_presentation::set_interpolation_hz(hz);
        pass("PG");
        available=false;pass("G");available=true;
        novel=false;pass("G");novel=true;
        g_menu_redraw=true;pass("G");g_menu_redraw=false;
        drain_diagnostic_sources=true;pass("G");drain_diagnostic_sources=false;
        g_scheduled_gpu=false;pass("G");g_scheduled_gpu=true;
    }
}
'''
        src = self.out / 'source_before_work.cpp'
        binary = self.out / 'source_before_work'
        src.write_text(cpp)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                   '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/host'),
                                   str(src), '-o', str(binary)], check=True, timeout=120)
        subprocess.run([str(binary)], check=True, timeout=10)

    def test_window_tail_observes_real_service_order_without_owning_the_slot(self):
        from cpp_source import scope
        host = (ROOT/'upstream/runtime/host/window.cpp').read_text()
        service = motion_slice(host) + '\n' + scope(host, 'void service_gpu_presentation(')
        service += '\n' + scope(host, 'int presentation_wait_timeout(')
        cpp = r'''
#include "presentation.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "gs/gpu/gpu.hpp"
#include <cassert>
#include <chrono>
namespace hp = host_presentation;
namespace tail = ps2::tail_trace;
using namespace std::chrono;
bool g_scheduled_gpu = true, g_menu_redraw = false;
bool g_window = true, available = false, needs_present = true, busy = false;
bool repeat_due = false;
constexpr unsigned SDL_WINDOW_MINIMIZED=1, SDL_WINDOW_HIDDEN=2;
unsigned SDL_GetWindowFlags(bool){return 0;}
unsigned calls = 0, interior_attempts = 0;
std::uint32_t marker = 11;
namespace ps2 {
std::uint32_t picture_frame(){return marker;}
namespace gs::gpu {
void suspend_presentation(){assert(false);}
bool scheduled_picture_available(){return available;}
bool scheduled_picture_needs_present(){return needs_present;}
bool scheduled_repeat_due(){return repeat_due;}
ScheduledMotionPair pair;
ScheduledMotionPair scheduled_motion_pair(){return pair;}
hp::Clock::time_point scheduled_source_deadline(){return pair.after_deadline;}
PictureAdmission present_scheduled_picture(bool repeat,bool redraw,const ScheduledMotionSlot *slot){
    assert(!repeat);
    if (slot) {
        assert(!needs_present && !redraw && slot->before == pair.before && slot->after == pair.after);
        assert(slot->hz == 240 && slot->ordinal && slot->expires <= pair.after_deadline);
        ++interior_attempts;
        return PictureAdmission::rejected; // a refusal must not become an old-picture repeat
    }
    ++calls;
    if (busy) return PictureAdmission::rejected;
    assert(hp::begin());
    hp::completed(true,calls<=2 ? marker : 0);
    return PictureAdmission::completed;
}
}
}
''' + service + r'''
int main(){
    tail::WindowPresentTrace trace;
    service_gpu_presentation(false,&trace); // edge not yet eligible
    available=true;
    hp::boundary.configure(1);
    assert(hp::boundary.begin(hp::Clock::now()+std::chrono::seconds(1)));
    service_gpu_presentation(false,&trace,true); // fresh picture, cap still closed
    service_gpu_presentation(false,&trace,true); // same pre decision must not spam
    assert(calls==0);
    hp::boundary.configure(240);
    busy=true;
    service_gpu_presentation(false,&trace,true); // rejected before native admission
    assert(calls==1 && hp::boundary.snapshot().presents==0);
    busy=false;
    service_gpu_presentation(false,&trace,true);
    assert(calls==2 && hp::boundary.snapshot().presents==1);
    needs_present=false;
    service_gpu_presentation(true,&trace); // no work, no phantom ACK
    assert(calls==2);
    // Out-of-range slow events and selected markers share a bounded owner.
    const auto now=hp::Clock::now();
    trace.decision(20,false,tail::WindowDecision::rejected,false,now-std::chrono::milliseconds(7),{});
    for (unsigned n=0;n<4092;++n) trace.record("window-test",20,0,0,now,now);
    std::fputs("[finished work]\n",stderr);
    trace.finish(stderr);

    namespace gpu=ps2::gs::gpu;
    hp::boundary.configure(0);
    hp::source_edge.configure_motion(240);
    const auto epoch=hp::source_edge.motion_epoch();
    constexpr auto left=1001ull, right=1002ull;
    const auto first=hp::Clock::now()-5ms;
    const auto next=first+16ms;
    hp::source_edge.time_motion_source(epoch,left,first-16ms,16ms);
    hp::source_edge.time_motion_source(epoch,right,next-16ms,16ms);
    gpu::pair={left,right,first,next,first+100us};
    repeat_due=true;
    needs_present=true;
    service_gpu_presentation(true); // always source first, even with a published interior
    assert(calls==3 && interior_attempts==0);
    g_menu_redraw=true;
    service_gpu_presentation(true);
    assert(calls==4 && interior_attempts==0 && !g_menu_redraw);
    needs_present=false;
    service_gpu_presentation(false); // busy queue, already available source: never redraw it
    assert(calls==4 && interior_attempts==0);
    available=false; // the original right endpoint exists, but is still held for its edge
    // Run one live-clock attempt. If preempted long enough for the 60-Hz pair
    // to expire, construct a fresh pair; no assertion depends on a sleep.
    for (int retry=0; retry<8 && !interior_attempts; ++retry) {
        const auto anchor=hp::Clock::now()-5ms;
        hp::source_edge.time_motion_source(epoch,left,anchor-16ms,16ms);
        hp::source_edge.time_motion_source(epoch,right,anchor,16ms);
        gpu::pair={left,right,anchor,anchor+16ms,anchor+100us};
        service_gpu_presentation(false); // continuous source work, never an idle/repeat turn
    }
    assert(calls==4 && interior_attempts==1);
    service_gpu_presentation(true);
    assert(calls==4 && interior_attempts==1);
    hp::source_edge.configure_motion(0); // resize/capture invalidates stale timing
    service_gpu_presentation(true);
    assert(calls==4 && interior_attempts==1);
}
'''
        unit, binary = self.out/'host-tail.cpp', self.out/'host-tail'
        unit.write_text(cpp)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler+['-std=c++20','-DPS2_GPU','-Wall','-Wextra','-Werror','-pthread',
                                 '-I'+str(ROOT/'upstream/runtime/host'), '-I'+str(ROOT/'native'),
                                 '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/runtime/src'),
                                 str(unit),'-o',str(binary)],
                       check=True,timeout=90)
        result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10,
                              env={**os.environ,'AT1_RENDER_TAIL_TRACE':'11:11',
                                   'AT1_SOURCE_ACK_WINDOW':'11:11','AT1_SOURCE_ACK_ROUTE':'0'})
        self.assertEqual(result.returncode,0,result.stdout+result.stderr[-1000:])
        lines=result.stderr.splitlines()
        self.assertRegex(lines[0],r'^\[native-source-ack\] frame=11 nanoseconds=\d+$')
        self.assertEqual(lines[1],'[finished work]')
        events=re.findall(r'^\[at1-tail\] kind=(window-present-[\w-]+) frame=(\d+) a=(\d+) b=(\d+) begin=(\d+) end=(\d+)$',
                          result.stderr,re.M)
        self.assertEqual([e[:3] for e in events],[(f'window-present-{phase}',str(marker),str(state))
                         for phase,marker,state in [('post',11,2),('pre',11,6),('pre',11,8),('pre',11,10),
                                                    ('post',11,5),('slow',20,4)]])
        self.assertGreater(int(events[1][3]),int(events[1][5]))  # closed until measured deadline
        self.assertEqual(lines[-1],'[at1-window-tail] records=4096 omitted=2')

    def test_future_marker_gives_unseen_predecessor_one_legal_turn(self):
        from cpp_source import scope
        runtime = ROOT/'upstream/runtime'
        gs = (runtime/'runtime/src/gs/gs.cpp').read_text()
        gpu = (runtime/'runtime/src/gs/gpu/gpu.cpp').read_text()
        host = (runtime/'host/window.cpp').read_text()
        loop = gs.split('    for (std::uint32_t n = 1; queue::render().peek',1)[1]
        ingress = '    for (std::uint32_t n = 1; queue::render().peek' + loop.split('        bool presented = false;',1)[0]
        egress = '        queue::render().pop(h);\n        if (presented) {' + loop.split(
            '        queue::render().pop(h);\n        if (presented) {',1)[1].split('\n}',1)[0] + '\n}'
        shim = r'''
namespace ps2::gs {
Rendered render_turn([[maybe_unused]] hp::SourceTurn &source_turn, double budget_ms=8.0) {
    queue::Header h{};
    const std::uint8_t *payload=nullptr;
    const auto start=::now;
'''
        marker = r'''
        const bool presented = h.type==queue::kPresent;
        ::now+=queue::render().message_cost;
        if (presented) gpu::seal(h.arg0);
'''
        gpu_owner = 'namespace ps2::gs::gpu {\n' + scope(gpu,'bool clocked_original(') + '\n' + scope(gpu,'bool pending_source_precedes(') + '\n}\n'
        host_owner = motion_slice(host) + '\n' + scope(host,'void service_gpu_presentation(').replace(
            'boundary.ready()', 'boundary.ready(now)').replace(
            'host_presentation::Clock::now() >= original_due', 'now >= original_due')
        slice_file = self.out/'source_turn_slice.hpp'
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        old_ingress, removed = re.subn(r'#ifdef PS2_GPU\n.*?\n#endif\n', '', ingress, flags=re.S)
        self.assertEqual(removed,1)  # original peek → dispatch path, no presentation guard
        for guarded, batched_budget, expected in ((False,False,1),(True,False,0),(True,True,2)):
            with self.subTest(guarded=guarded, batched_budget=batched_budget):
                observed = (ingress if guarded else old_ingress).replace('std::chrono::steady_clock::now()', '::now')
                if batched_budget:
                    observed, replacements = re.subn(r'n > 1 &&', '!(n & 7u) &&', observed)
                    self.assertEqual(replacements,1)
                slice_file.write_text(gpu_owner + shim + observed + marker + egress + '\n}\n' + host_owner)
                binary = self.out/'source-turn'
                subprocess.run(compiler+['-std=c++20','-DPS2_GPU','-Wall','-Wextra','-Werror','-pthread',
                                         '-I'+str(runtime/'host'),'-I'+str(runtime/'runtime/include'),'-I'+str(ROOT/'native'),
                                         '-I'+str(runtime/'runtime/src'),
                                         '-I'+str(self.out),str(ROOT/'tests/source_turn_cpu.cpp'),'-o',str(binary)],
                               check=True,timeout=90)
                result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
                self.assertEqual(result.returncode,expected,result.stdout+result.stderr)
                if not guarded:
                    self.assertEqual(result.stderr, 'source 10 replaced before its first legal present slot\n')
                if batched_budget:
                    self.assertEqual(result.stderr, 'render slice crossed its budget before returning to the presenter\n')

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
#include <cstdint>
#include <string>
std::string steps;
int elapsed=0;
bool unlimited,device_clock;
bool no_limit(){return unlimited;}
bool audio_paced(){return device_clock;}
namespace ps2 {
    namespace os { std::string env(const char *){return {};} }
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
        std::uint64_t motion_hz(){return 0;}
        std::uint64_t timing_epoch(){return 0;}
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
struct TimedSourcePost {
    std::uint64_t source, epoch;
    std::chrono::milliseconds &begin, &end;
    void post() const {
        begin=WaitLog::Clock::now();
        ps2::post_present();
        end=WaitLog::Clock::now();
    }
};
void pace(const TimedSourcePost *staged=nullptr){assert(!staged);steps+='c';elapsed+=5;}
void frame(bool g_scheduled_gpu,bool drain_diagnostic_sources){
    const bool align_source_clock = ''' + clock + '    assert(motion_session==align_source_clock);\n    const bool stage_on_edge=prepare_source_early;\n' + sample + r'''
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
        from cpp_source import scope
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
        from cpp_source import scope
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
                        worker.index('acknowledge_present(j.present_frame,true,j.window_receipts,j.source_viewport_matches,j.side_balloon,j.pointer_geometry);'))
        self.assertIn('fail_lost_presentation();', source)
        from cpp_source import scope
        viewport = scope(source, 'WindowReceipts encode_picture(')
        self.assertIn('picture_viewport(words)', viewport)
        self.assertIn('words[5]', scope(source, 'FittedViewport picture_viewport('))  # immutable picture words
        self.assertIn('g_picture.widescreen', source)

    def test_native_settings_share_refresh_aware_preset_owner(self):
        owner = ROOT / 'native/at1_player_settings.hpp'
        self.assertTrue(owner.is_file())
        self.assertFalse((ROOT / 'upstream/runtime/host/at1_player_settings.hpp').exists())
        host = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('host_presentation::rates_for_display(at1_player_settings::presentation_rates,hz,g_settings.draft.fps)', host)
        self.assertIn('host_settings::cycle(g_settings.draft.fps,step,rates)', host)


if __name__ == '__main__':
    unittest.main()

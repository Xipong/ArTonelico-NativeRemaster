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


def test_source_tick_publishes_new_frame_to_each_consumer(tmp_path):
    from cpp_source import scope
    system = (ROOT / 'upstream/runtime/runtime/src/system.cpp').read_text()
    fixture = (ROOT / 'tests/host_source_tick.cpp').read_text()
    unit, binary = tmp_path/'source-tick.cpp', tmp_path/'source-tick'
    unit.write_text(fixture.replace('/* SOURCE_TICK */', scope(system, 'void vblank()')))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror',
                               str(unit), '-o', str(binary)], check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=10)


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


    def test_native_display_readback_refusal_clears_capture(self):
        from cpp_source import scope
        gpu = (ROOT / 'upstream/runtime/runtime/src/render/gpu/gpu.cpp').read_text()
        display = scope(gpu, 'bool display(const DisplaySource &src,')
        fixture = r"""
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <vector>
struct DisplaySource { std::uint64_t native_color; };
constexpr unsigned At1HalTextureAspect_All=1;
bool ready=true;
bool device_error=false;
unsigned phase=0;
void flush_all() { assert(phase++==0); }
namespace hw {
struct Picture {
    unsigned color,width,height;
    explicit operator bool() const {return color!=0;}
};
Picture scene_read_color(std::uint64_t source) {
    assert(phase++==1);
    return source==17 ? Picture{23,3,2} : Picture{};
}
}
bool read_native_surface_pixels(unsigned color,unsigned width,unsigned height,
                                unsigned aspect,std::vector<std::uint32_t> &out) {
    assert(phase++==2 && color==23 && width==3 && height==2 && aspect==At1HalTextureAspect_All);
    if (device_error) throw std::runtime_error("readback device error");
    if (!ready) return false;
    out={1,2,3,4,5,6};
    return true;
}
""" + display + r"""
int main() {
    std::vector<std::uint32_t> pixels;
    std::uint32_t w=0,h=0;
    assert(display({17},pixels,w,h) && phase==3 && w==3 && h==2 && pixels.back()==6);
    ready=false;phase=0;
    assert(!display({17},pixels,w,h) && phase==3 && !w && !h && pixels.empty());
    ready=true;phase=0;
    assert(display({17},pixels,w,h) && phase==3);
    phase=0;
    assert(!display({18},pixels,w,h) && phase==2 && !w && !h && pixels.empty());
    device_error=true;phase=0;
    bool surfaced=false;
    try {display({17},pixels,w,h);} catch(const std::runtime_error &) {surfaced=true;}
    assert(surfaced && phase==3);
}
"""
        unit = self.out / 'native-display-readback.cpp'
        binary = self.out / 'native-display-readback'
        unit.write_text(fixture)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler + ['-std=c++20','-Wall','-Wextra','-Werror',str(unit),'-o',str(binary)],
                       check=True,timeout=30)
        subprocess.run([str(binary)],check=True,timeout=10)

    def test_clocked_original_waits_passively_with_bounded_slices(self):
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
bool wake_during_lookup=false, waited_for_marker=false, passive_wait=false, precise_supported=true;
namespace host_presentation {
struct Clock {
    using duration=std::chrono::nanoseconds;
    using time_point=std::chrono::time_point<Clock,duration>;
    static time_point now(){return time_point{100ms};}
};
struct {
    bool active=true, motion=false;
    bool original_clocked() const {return active;}
    int motion_hz() const {return motion ? 240 : 0;}
} source_edge;
}
namespace hp = host_presentation;
hp::Clock::time_point deadline{}, original_due{}, acquire_wake{}, protected_handoff{};
namespace ps2 {
std::uint32_t render_wake_ticket(){return ticket;}
bool wait_render_deadline(hp::Clock::time_point at,std::uint32_t observed,bool held_marker,bool passive) {
    assert(observed==ticket);
    target=at.time_since_epoch();waited_for_marker=held_marker;passive_wait=passive;
    return precise_supported;
}
namespace renderer::gpu {
hp::Clock::time_point scheduled_source_deadline() {
    if (wake_during_lookup) ++ticket;
    return deadline;
}
hp::Clock::time_point scheduled_source_acquire_wake() { return acquire_wake; }
hp::Clock::time_point protected_source_acquire_until() { return protected_handoff; }
struct PreparedOriginal { hp::Clock::time_point deadline; };
PreparedOriginal prepared_original() {
    if (wake_during_lookup) ++ticket;
    return {original_due};
}
}
}
''' + helper + r'''
int main(){
    deadline=hp::Clock::now()+3500us;
    acquire_wake=hp::Clock::now()+1500us;
    assert(wait_for_original_deadline(false,9) && target==101500us && !waited_for_marker && passive_wait);
    acquire_wake=hp::Clock::now()-500us;
    assert(wait_for_original_deadline(false,9) && target==103500us && !waited_for_marker && passive_wait);
    acquire_wake={};
    deadline=hp::Clock::now()-200us; protected_handoff=hp::Clock::now()+600us;
    assert(wait_for_original_deadline(true,9) && target==100600us && waited_for_marker && passive_wait);
    assert(!wait_for_original_deadline(false,9));
    protected_handoff={};
    deadline=hp::Clock::now()+5500us;
    assert(wait_for_original_deadline(false,9) && target==104ms && !waited_for_marker && passive_wait);
    assert(wait_for_original_deadline(true,9) && target==102ms && waited_for_marker && passive_wait);
    deadline=hp::Clock::now()+8ms;
    assert(!wait_for_original_deadline(false,9));
    assert(wait_for_original_deadline(true,9) && target==102ms && waited_for_marker && passive_wait);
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
    hp::source_edge.motion=true;
    wake_during_lookup=false;
    deadline=hp::Clock::now()-250us; // sample time passed while the previous present held the cap
    original_due=hp::Clock::now()+1500us;
    assert(!wait_for_original_deadline(false,10)); // an idle wait can still service a motion slot
    assert(wait_for_original_deadline(true,10) && target==101500us && waited_for_marker && !passive_wait);
    wake_during_lookup=true;
    assert(!wait_for_original_deadline(true,10) && ticket==11);
    wake_during_lookup=false;
    original_due={}; // the source already lost its protected turn
    assert(!wait_for_original_deadline(true,11));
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
namespace ps2::renderer::gpu {
bool prepare_scheduled_source_drawable(){return false;}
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
#include "render/gpu/gpu.hpp"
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
namespace renderer::gpu {
void suspend_presentation(){assert(false);}
bool prepare_scheduled_source_drawable(){return false;}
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

    namespace gpu=ps2::renderer::gpu;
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
        gs = (runtime/'runtime/src/render/renderer.cpp').read_text()
        gpu = (runtime/'runtime/src/render/gpu/gpu.cpp').read_text()
        host = (runtime/'host/window.cpp').read_text()
        loop = gs.split('    for (std::uint32_t n = 1; queue::render().peek',1)[1]
        ingress = '    for (std::uint32_t n = 1; queue::render().peek' + loop.split('        bool presented = false;',1)[0]
        egress = '        if (presented) return Rendered::presented;' + loop.split(
            '        if (presented) return Rendered::presented;',1)[1].split('\n}',1)[0] + '\n}'
        shim = r'''
namespace ps2::renderer {
Rendered render_turn([[maybe_unused]] hp::SourceTurn &source_turn, double budget_ms=8.0) {
    [[maybe_unused]] std::optional<gpu::PreparedOriginal> original_before_work;
    queue::Header h{};
    const std::uint8_t *payload=nullptr;
    const auto start=::now;
'''
        marker = r'''
        const bool presented = h.type==queue::kPresent;
        ::now+=queue::render().message_cost;
        if (presented) {
            const auto prior = g_received_sources.load();
            receive_source_marker(h);
            assert(g_received_sources.load()==prior+1);
            gpu::seal(h.arg0);
        }
'''
        receive_source = 'namespace ps2::renderer {\n' + scope(gs, 'static void receive_source_marker(') + '\n}\n'
        gpu_owner = 'namespace ps2::renderer::gpu {\n' + '\n'.join(scope(gpu, name) for name in (
            'bool clocked_original(', 'PresentationClock::time_point original_surface_deadline(',
            'bool pending_source_precedes(', 'PreparedOriginal prepared_original(')) + '\n}\n'
        host_owner = motion_slice(host) + '\n' + scope(host,'void service_gpu_presentation(').replace(
            'boundary.ready()', 'boundary.ready(now)').replace(
            'host_presentation::Clock::now() >= original_due', 'now >= original_due')
        slice_file = self.out/'source_turn_slice.hpp'
        queue = (runtime/'runtime/src/render/queue.hpp').read_text()
        (self.out/'source_queue_types.hpp').write_text(scope(queue, 'enum Type :') + ';\n')
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        # The negative control dispatches immediately after the time budget
        # check, without giving a prepared source its presentation turn.
        work_guard = 'if (const bool motion='
        old_ingress = ingress[:ingress.index('        ' + work_guard)]
        for guarded, batched_budget, protect_native_work, expected in (
            (False,False,False,1),(True,False,True,0),(True,True,True,2),(True,False,False,3)
        ):
            with self.subTest(guarded=guarded, batched_budget=batched_budget, protect_native_work=protect_native_work):
                observed = (ingress if guarded else old_ingress).replace('std::chrono::steady_clock::now()', '::now')
                if batched_budget:
                    observed, replacements = re.subn(r'n > 1 &&', '!(n & 7u) &&', observed)
                    self.assertEqual(replacements,1)
                if guarded and not protect_native_work:
                    observed = observed.replace(scope(observed, work_guard), '')
                slice_file.write_text(gpu_owner + receive_source + shim + observed + marker + egress + '\n}\n' + host_owner)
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
                if guarded and not protect_native_work:
                    self.assertEqual(result.stderr, "next native draw crossed the prepared original's presentation deadline\n")
                if guarded and not batched_budget and protect_native_work:
                    subprocess.run([str(binary),'motion'],check=True,timeout=10)
                    subprocess.run([str(binary),'handoff'],check=True,timeout=10)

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
    inline constexpr unsigned max_motion_playout_ticks=3;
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

if __name__ == '__main__':
    unittest.main()

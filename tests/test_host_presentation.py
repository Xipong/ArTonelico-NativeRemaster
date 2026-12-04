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

    def test_continuous_presenter_runs_when_the_source_queue_is_busy(self):
        from cpp_source import scope
        host = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        service = scope(host, 'void service_gpu_presentation(').replace('boundary.ready()', 'boundary.ready(now)')
        unit = self.out / 'continuous-host.cpp'
        binary = self.out / 'continuous-host'
        unit.write_text(r'''
#include "presentation.hpp"
#include "ps2/at1_tail_trace.hpp"
#include <cassert>
#include <chrono>
namespace hp=host_presentation;
using namespace std::chrono;
hp::Clock::time_point now{};
bool g_scheduled_gpu=true,g_menu_redraw=false,g_window=true;
unsigned flags=0,calls=0,suspends=0;
constexpr unsigned SDL_WINDOW_MINIMIZED=1,SDL_WINDOW_HIDDEN=2;
unsigned SDL_GetWindowFlags(bool) { return flags; }
namespace ps2 {
unsigned picture_frame() { return 7; }
namespace renderer::gpu {
enum class PictureAdmission { no_work,deferred,pending,completed,rejected };
bool ready=true,fail=false;
void suspend_presentation() { ++suspends; }
bool scheduled_picture_available() { return ready; }
PictureAdmission present_scheduled_picture(bool redraw) {
    assert(redraw==g_menu_redraw);
    if(fail)return PictureAdmission::rejected;
    assert(hp::boundary.begin(now));
    ++calls;hp::boundary.completed(true,now);
    return PictureAdmission::completed;
}
}
}
''' + service + r'''
int main() {
    for(int rate : {70,73,117,144,165,170,240}) {
        hp::boundary.configure(rate);calls=0;
        for(int i=0;i<rate;++i) {
            now=hp::Clock::time_point(seconds(10)+nanoseconds(std::int64_t(i)*1'000'000'000/rate));
            // Busy ingress is not a reason to suppress a render invocation.
            service_gpu_presentation(false);
            service_gpu_presentation(false); // hard cap: no duplicate slot
        }
        assert(calls==unsigned(rate));
    }
    hp::boundary.configure(0);g_menu_redraw=true;
    ps2::renderer::gpu::fail=true;service_gpu_presentation();assert(g_menu_redraw);
    ps2::renderer::gpu::fail=false;service_gpu_presentation();assert(!g_menu_redraw);
    flags=SDL_WINDOW_MINIMIZED;service_gpu_presentation();assert(suspends==1);
    flags=0;ps2::renderer::gpu::ready=false;
    const auto previous=calls;service_gpu_presentation();assert(calls==previous);
}
''')
        compiler=shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler+['-std=c++20','-DPS2_GPU','-Wall','-Wextra','-Werror','-pthread',
            '-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
            '-I'+str(ROOT/'native'),str(unit),'-o',str(binary)],check=True,timeout=60)
        subprocess.run([str(binary)],check=True,timeout=10)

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

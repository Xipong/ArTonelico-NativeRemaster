"""CPU execution of the production native-present capture lifecycle."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[3]


class PresentCapture(unittest.TestCase):
    def test_capture_request_lifecycle(self):
        with tempfile.TemporaryDirectory(prefix='present-capture-',dir=os.environ.get('AGENT_RUN_DIR')) as directory:
            output=Path(directory)
            binary=output/'present-capture'
            runtime=ROOT/'upstream/runtime/runtime'
            command=[*shlex.split(os.environ.get('CXX','c++')),'-std=c++20','-Wall','-Wextra','-Werror',
                     '-I'+str(runtime/'src'),'-I'+str(runtime/'include'),'-I'+str(runtime.parent/'engine/include'),
                     '-I'+str(ROOT/'tests/vendor/wgpu-native/include'),
                     str(ROOT/'tests/rendering/presentation/present_capture_cpu.cpp'),str(runtime/'src/os.cpp'),'-o',str(binary)]
            compile_result=subprocess.run(command,capture_output=True,text=True,timeout=90)
            self.assertEqual(compile_result.returncode,0,compile_result.stdout+compile_result.stderr)
            run=subprocess.run([str(binary),str(output)],capture_output=True,text=True,timeout=20)
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)
            self.assertIn('PASS requested capture lifecycle',run.stdout)


    def test_capture_hold_retires_only_owned_source(self):
        # Keep the live scheduled capture check from the retired packed
        # presentation fixture on the current GPU owner. Substitute only
        # the clock, worker handoff and capture request tracker.
        gpu=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
        owner=gpu[gpu.index('bool capture_source_pending() {'):gpu.index('\nnamespace {\nvoid retained_blit_words',gpu.index('bool capture_source_pending() {'))]
        fixture=r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <vector>
namespace host_presentation {
struct Clock {
    using time_point=std::chrono::steady_clock::time_point;
    static inline time_point time=time_point{}+std::chrono::seconds(100);
    static time_point now(){return time;}
};
}
using Clock=host_presentation::Clock;
bool g_scheduled_presentation=true,g_surface=true;
unsigned g_surface_width=1280,g_surface_height=720;
std::atomic<bool> g_device_lost{false};
struct Picture {
    bool available=true;
    std::uint64_t capture_frame=801;
    Clock::time_point capture_deadline{};
} g_picture;
struct Requests {
    std::set<std::uint64_t> frames{801,900};
    std::vector<std::string> reasons;
    bool requested(std::uint64_t frame) const {return frames.contains(frame);}
    void discard(std::uint64_t frame,const char *why) {
        assert(frame==g_picture.capture_frame);frames.erase(frame);reasons.emplace_back(why);
    }
} g_present_capture;
namespace post {
unsigned drains{};
bool completes=false;
void drain(){++drains;if(completes){g_present_capture.frames.erase(801);completes=false;}}
}
'''
        fixture+=owner+r'''
int main(){
    using namespace std::chrono_literals;
    const auto arm=[] {
        g_present_capture.frames.insert(801);
        g_picture.capture_deadline=Clock::now()+2s;
    };
    assert(!capture_source_pending() && !post::drains); // ordinary play
    arm();
    assert(capture_source_pending() && post::drains==1 && g_present_capture.requested(801));
    Clock::time+=1999ms;
    assert(capture_source_pending() && g_picture.capture_frame==801);
    Clock::time+=1ms;
    assert(!capture_source_pending() && !g_present_capture.requested(801) && !g_picture.capture_deadline.time_since_epoch().count());
    assert(g_present_capture.requested(900) && g_present_capture.reasons.back()=="presentation deadline timed out");

    arm();post::completes=true; // asynchronous native completion retires the exact request
    assert(!capture_source_pending() && !g_picture.capture_deadline.time_since_epoch().count());
    assert(g_present_capture.requested(900));

    for (unsigned fault=0;fault<3;++fault) {
        arm();
        if(fault==0)g_surface=false;
        if(fault==1)g_surface_width=0;
        if(fault==2)g_surface_height=0;
        assert(!capture_source_pending() && !g_present_capture.requested(801));
        assert(g_present_capture.requested(900) && g_present_capture.reasons.back()=="drawable unavailable");
        g_surface=true;g_surface_width=1280;g_surface_height=720;
    }
    // Disabled or lost owner never drains. The shutdown/reset owner cancels
    // the outstanding capture separately rather than presenting stale pixels.
    arm();const auto before=post::drains;
    g_device_lost=true;assert(!capture_source_pending());
    g_device_lost=false;g_picture.available=false;assert(!capture_source_pending());
    g_picture.available=true;g_scheduled_presentation=false;assert(!capture_source_pending());
    assert(post::drains==before && g_present_capture.requested(801));
}
'''
        with tempfile.TemporaryDirectory(prefix='capture-hold-',dir=os.environ.get('AGENT_RUN_DIR')) as directory:
            output=Path(directory);source=output/'hold.cpp';source.write_text(fixture);binary=output/'hold'
            command=[*shlex.split(os.environ.get('CXX','c++')),'-std=c++20','-Wall','-Wextra','-Werror',
                     '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',str(source),'-o',str(binary)]
            result=subprocess.run(command,capture_output=True,text=True,timeout=90)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=20,
                                  env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)


if __name__=='__main__':
    unittest.main()

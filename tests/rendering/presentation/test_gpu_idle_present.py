"""Run the actual PLAYER idle-repeat admission with instrumented host/queue APIs."""
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp'


def test_idle_repeat_does_not_wait_or_take_canonical_credit(tmp_path):
    gpu = GPU.read_text()
    admit = gpu[gpu.index('bool scheduled_repeat_due('):gpu.index('bool capture_source_pending(')]
    tracker_start = gpu.index('struct LiveSubmissions {')
    tracker_end = gpu.index('} g_live_submissions;', tracker_start) + len('} g_live_submissions;')
    tracker = gpu[tracker_start:tracker_end] + '\n'
    handoff_begin = gpu.find('bool try_idle()', gpu.index('namespace post {', gpu.index('struct LiveSubmissions')))
    # Use the production ownership check and record wake requests in the fixture.
    handoff = gpu[handoff_begin:gpu.index('\n}', handoff_begin)+2] if handoff_begin >= 0 else ''
    cpp = r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <span>
using At1HalSubmissionIndex=std::uint64_t;
using At1HalCommandBuffer=int;
int g_device=1,g_queue=1;
int polls=0,blocking_polls=0,drains=0,presents=0,idle_wakes=0;
At1HalSubmissionIndex sequence=0;
bool empty=false;
bool at1HalDevicePoll(int,bool wait,const At1HalSubmissionIndex *) {
    ++polls; blocking_polls+=wait; return empty;
}
std::uint64_t at1HalSubmit(int,int,const At1HalCommandBuffer *) {return ++sequence;}
enum At1HalQueueWorkDoneStatus { At1HalQueueWorkDoneStatus_Success };
using At1HalStringView=int;
struct At1HalQueueWorkDoneCallbackInfo {
    void *userdata1{};
    void (*callback)(At1HalQueueWorkDoneStatus,At1HalStringView,void *){};
};
#define AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT {}
// This fixture drives only the driver's empty-queue verdict. Completion
// receipts and delayed polling are covered in the full GPU handoff fixture.
void at1HalQueueOnSubmittedWorkDone(int,const At1HalQueueWorkDoneCallbackInfo &) {}
void require_live_device() {}
namespace ps2::terminal_log {
void report(const char *,const char *,unsigned long long) { std::abort(); }
}
[[noreturn]] void exit_failed_presentation() { std::abort(); }
struct LiveStep {
    enum Kind { fence, queue };
    LiveStep(Kind,const char *,std::uint64_t,std::uint64_t,unsigned) {}
};
struct Capture { bool pending{}; bool armed() const {return pending;} } g_present_capture;
bool available=true,needed=false,finish_on_drain=false;
namespace host_presentation {
struct Clock {
    using time_point=std::chrono::steady_clock::time_point;
    static inline time_point time=time_point{}+std::chrono::milliseconds(100);
    static time_point now() {return time;}
};
struct Boundary { bool ready(Clock::time_point) const {return true;} } boundary;
}
using PresentationClock=host_presentation::Clock;
struct Picture {
    PresentationClock::time_point repeat_after{};
    std::uint64_t frame{};
} g_picture;
bool clocked_original(const Picture &) {return false;}
PresentationClock::time_point original_surface_deadline(const Picture &) {return {};}
std::uint64_t native_pointer_source_frame(std::uint64_t source) {return source;}
unsigned g_delayed_count=0;
std::uint64_t g_canonical_worker_source=0;
void retry() {host_presentation::Clock::time+=std::chrono::milliseconds(1);}
bool g_scheduled_surface_visible=false;
std::atomic<bool> g_present_inflight{false};
std::atomic<std::uint64_t> g_pending_present_source{0};
bool scheduled_picture_available(){return available;}
bool scheduled_picture_needs_present(){return needed;}
enum class PictureAdmission { no_work, deferred, pending, completed, rejected };
namespace { PictureAdmission present_retained(bool handoff_idle) { assert(handoff_idle);++presents;return PictureAdmission::completed; } }
'''
    cpp += tracker + r'''
namespace post {
struct State { std::atomic<bool> busy{false}; } state, *g_state=&state;
bool render_wake=false;
void request_idle_wake() {++idle_wakes;}
'''
    cpp += handoff + r'''
void drain() {
    ++drains;
    state.busy=false;
    if(finish_on_drain) needed=false;
}
}
'''
    cpp += admit + r'''
int main() {
    using Result=PictureAdmission;
    g_present_inflight=true;
    assert(present_scheduled_picture(true,false)==Result::pending && !presents && !drains);
    g_present_inflight=false;
    post::state.busy=true;
    assert(present_scheduled_picture(true,false)==Result::deferred);
    assert(!drains && !presents && !polls); // don't wait for an optional CPU handoff
    post::state.busy=false;
    assert(!scheduled_repeat_due());
    assert(present_scheduled_picture(true,false)==Result::no_work && !polls);
    retry();
    for (unsigned i=1; i<LiveSubmissions::limit(); ++i) g_live_submissions.submit(1);
    assert(present_scheduled_picture(true,false)==Result::deferred);
    assert(polls==1 && !blocking_polls && !presents && !drains); // preserve a source credit
    empty=true;
    retry();
    assert(present_scheduled_picture(true,false)==Result::completed);
    assert(polls==2 && !blocking_polls && presents==1 && !drains);
    assert(present_scheduled_picture(true,false)==Result::completed); // empty queue: no extra poll
    assert(polls==2 && presents==2);
    g_present_capture.pending=true;
    assert(present_scheduled_picture(true,false)==Result::deferred);
    retry();
    g_pending_present_source=15;
    g_present_capture.pending=false;
    assert(present_scheduled_picture(true,false)==Result::deferred);
    assert(g_pending_present_source==15);
    // Never shed canonical first attempts, acquire retries or forced redraw.
    needed=true;
    post::state.busy=true;
    assert(present_scheduled_picture(false,false)==Result::completed && drains==1 && presents==3);
    needed=false;
    assert(present_scheduled_picture(false,true)==Result::completed && drains==2 && presents==4);
    // Source became redundant while waiting: reclassify without claiming
    // spare credit or the exact pending token.
    needed=true; finish_on_drain=true;
    assert(present_scheduled_picture(true,false)==Result::no_work && drains==3 && presents==4 && g_pending_present_source==15);
    assert(present_scheduled_picture(false,false)==Result::no_work && drains==3 && presents==4);
    assert(!blocking_polls);

    // A due DX12 original leaves the exact source to the worker without
    // waiting for it or spending a spare slot on a repeated picture.
    needed=true;g_scheduled_surface_visible=true;post::render_wake=true;post::state.busy=true;
    g_picture.frame=15;
    assert(present_scheduled_picture(false,false)==Result::pending);
    assert(g_canonical_worker_source==15 && idle_wakes==1 && drains==3 && presents==4);
}
'''
    source = tmp_path / 'present.cpp'
    target = tmp_path / 'present'
    source.write_text(cpp)
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O2', '-Wall', '-Wextra',
                    '-Werror', '-pthread', source, '-o', target], check=True, timeout=30)
    env = os.environ.copy()
    env.pop('AT1_GPU_SUBMISSION_DEPTH_QA', None)
    subprocess.run([target], env=env, check=True, timeout=10)
    subprocess.run([target], env=env | {'AT1_GPU_SUBMISSION_DEPTH_QA': '4'}, check=True, timeout=10)

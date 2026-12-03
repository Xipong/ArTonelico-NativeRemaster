"""Ordered native input and the actual system frame adapter; no retail inputs."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]

class NativeInputEvents(unittest.TestCase):
    def compile_run(self, source, environment=None):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)
            cpp=path/'events.cpp';cpp.write_text(source)
            exe=path/'events'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread',
                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),
                '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                str(cpp),'-o',str(exe)],check=True,timeout=60)
            run = subprocess.run([str(exe)],capture_output=True,text=True,timeout=30,
                                 env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0',**(environment or {})})
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)
            return run.stderr

    def test_timeline(self):
        self.compile_run((ROOT/'tests/input/native_input_events.cpp').read_text())

    def test_actual_runtime_frame_adapter(self):
        code=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
        pad=code[code.index('struct PadSample {'):code.index('// the quick keys F5')]
        tracing=code[code.index('namespace ps2::input_edge_trace {'):code.index('\nnamespace ps2 {')]
        latch=code[code.index('std::mutex g_pad_lock;'):code.index('void time_frames()')]
        setters=code[code.index('void submit_native_input('):code.index('std::uint16_t pad_rumble(')]
        trace = self.compile_run('''
#include "at1_input_events.hpp"
#include "desktop_pointer.hpp"
#include "ps2/at1_tail_trace.hpp"
'''+tracing+'''
namespace tail_trace=ps2::tail_trace;
namespace input_edge_trace=ps2::input_edge_trace;
#include <mutex>
#include <cstring>
#include <cassert>
#include <cstdio>
std::uint64_t g_frames=1;
'''+pad+'''
PadSample observed[2];
bool replay_active(){return false;}
namespace quick { void pads_hook(PadSample (&)[2],unsigned &){} }
namespace iop::sio2 {
void set_buttons(int p,std::uint16_t v){observed[p].buttons=v;}
void set_axis(int p,int a,std::uint8_t v){observed[p].axes[a]=v;}
void set_pressure(int p,int b,std::uint8_t v){(b==8?observed[p].l2:observed[p].r2)=v;}
void set_connected(int p,bool v){observed[p].connected=v;}
}
'''+latch+setters+'''
int main(){
 using namespace at1::input;
 tail_trace::DeferEvents trace;
 submit_native_input({Action::right,Edge::press,Source::desktop,0,0,42});
 latch_pads_now();assert(observed[0].buttons==(1u<<5));
 submit_native_input({Action::right,Edge::release,Source::desktop,0,0,43});
 latch_pads_now();assert(!observed[0].buttons);
 submit_native_input({Action::confirm,Edge::press,Source::desktop});
 submit_native_input({Action::confirm,Edge::release,Source::desktop});
 latch_pads_now();assert(observed[0].buttons==(1u<<13));
 const auto frame=native_input_frame();assert(frame.count==2 && frame.released[0]==bit(Action::confirm));
 latch_pads_now();assert(!observed[0].buttons);
 submit_native_input({Action::skip_movie,Edge::press,Source::desktop});
 submit_native_input({Action::skip_movie,Edge::release,Source::desktop});
 latch_pads_now();assert(!observed[0].buttons && take_native_movie_skip() && !take_native_movie_skip());
 submit_native_input({Action::skip_movie,Edge::press,Source::controller});
 latch_pads_now();assert(!take_native_movie_skip());
 submit_native_input({Action::skip_movie,Edge::press,Source::desktop});
 latch_pads_now();revoke_native_input(Source::desktop,0);assert(!take_native_movie_skip());
 latch_pads_now();assert(!take_native_movie_skip());
 set_pad_buttons(1u<<14,0);set_pad_buttons(0,0);
 latch_pads_now();assert(observed[0].buttons==(1u<<14));
 latch_pads_now();assert(!observed[0].buttons);
 submit_native_input({Action::confirm,Edge::press,Source::controller});
 submit_native_input({Action::confirm,Edge::release,Source::controller});
 revoke_native_input(Source::controller,0);latch_pads_now();assert(!observed[0].buttons);
 submit_native_input({Action::confirm,Edge::press,Source::controller,1});
 set_pad_connected(1,true);set_pad_axis(0,200,1);latch_pads_now();
 assert(observed[1].connected&&observed[1].buttons==(1u<<13)&&observed[1].axes[0]==200);
 set_pad_connected(1,false);latch_pads_now();assert(!observed[1].connected&&!observed[1].buttons);
 submit_native_input({Action::confirm,Edge::press,Source::desktop});latch_pads_now();
 assert(native_input_frame().down[0]==bit(Action::confirm));
 submit_native_input({Action::cancel,Edge::press,Source::desktop});
 submit_native_input({Action::cancel,Edge::release,Source::desktop});
 auto &bridge=desktop_input::pointer_bridge();
 bridge.publish_environment({true,true,false,1});
 bridge.publish({desktop_input::SurfaceKind::menu,77,20,true,true});
 bridge.click(20,1000,1000,false);
 desktop_input::keyboard_navigation().publish(20,1);
 reset_native_input();
 desktop_input::PointerCommand old_click;assert(!bridge.take(20,77,old_click));
 assert(!desktop_input::keyboard_navigation().active(20,bridge.environment()));
 assert(native_input_frame().count==0 && native_input_frame().down[0]==0);
 latch_pads_now();assert(observed[1].axes[0]==128 && observed[0].buttons==0);
 std::puts("actual runtime input latch PASS");
}
''', {'AT1_INPUT_EDGE_TRACE_QA':'1','AT1_RENDER_TAIL_TRACE':'1:1'})
        press = (42 << 32) | (1 << 31) | (3 << 16) | (1 << 5)
        release = (43 << 32) | (3 << 16)
        rows = [line.split()[1:5] for line in trace.splitlines()]
        self.assertEqual(rows,[['kind=input-ee-latch','frame=1','a=1',f'b={press}'],
                               ['kind=input-ee-latch','frame=1','a=2',f'b={release}']])

    def test_all_poll_trace_keeps_unchanged_controller_responses(self):
        system=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
        sio2=(ROOT/'upstream/runtime/runtime/src/iop/sio2.cpp').read_text()
        tracing=system[system.index('namespace ps2::input_edge_trace {'):system.index('\nnamespace ps2 {')]
        pad=sio2[sio2.index('constexpr std::uint8_t kDigital'):sio2.index('struct Dma {')]
        controller=sio2[sio2.index('void controller('):sio2.index('std::uint8_t xor_of(')]
        source='''
#include "ps2/at1_tail_trace.hpp"
#include <cassert>
#include <deque>
#include <vector>
'''+tracing+'''
std::uint64_t frame=25;
namespace ps2 { std::uint64_t frames_run(){return frame;} }
namespace tail_trace=ps2::tail_trace;
namespace input_edge_trace=ps2::input_edge_trace;
'''+pad+'''
Pad g_pads[2];
Feel g_feel[2];
std::deque<std::uint8_t> g_in,g_out;
bool pad_log(){return false;}
void no_device(){assert(false);}
void log_pad_command(int,std::uint8_t,const std::vector<std::uint8_t>&,const Pad&){}
'''+controller+'''
int main(){
 tail_trace::DeferEvents trace;
 g_pads[0].connected=g_pads[1].connected=true;
 g_out.resize(9);
 g_in={0x01,0x42};
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xff);
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xff);
 g_pads[0].buttons=0x0200;
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xfd);
 controller(0,0,9);assert(g_out[3]==0xff&&g_out[4]==0xfd);
 controller(0,0,4); // no complete button response
 g_pads[0].config=true;controller(0,0,9);g_pads[0].config=false;
 controller(1,0,9);
 g_in={0x01,0x41};controller(0,0,9);
 ++frame;g_in={0x01,0x42};controller(0,0,9);
}
'''
        response=[('input-sio2-response','0'),('input-sio2-response','512')]
        all_polls=[('input-sio2-poll','0'),response[0],('input-sio2-poll','0'),
                   ('input-sio2-poll','512'),response[1],('input-sio2-poll','512')]
        for mode,expected in [('0',[]),('1',response),('2',all_polls)]:
            with self.subTest(mode=mode):
                trace=self.compile_run(source,{'AT1_INPUT_EDGE_TRACE_QA':mode,'AT1_RENDER_TAIL_TRACE':'25:25'})
                fields=[line.split()[1:5] for line in trace.splitlines()]
                self.assertEqual(fields,[[f'kind={kind}','frame=25',f'a={buttons}',f'b={buttons}']
                                         for kind,buttons in expected])

    def test_actual_replay_frame_adapter(self):
        code=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
        quick=(ROOT/'upstream/runtime/runtime/src/quick_keys.inc').read_text()
        pad=code[code.index('struct PadSample {'):code.index('// the quick keys F5')]
        tracing=code[code.index('namespace ps2::input_edge_trace {'):code.index('\nnamespace ps2 {')]
        latch=code[code.index('std::mutex g_pad_lock;'):code.index('void time_frames()')]
        setters=code[code.index('void submit_native_input('):code.index('std::uint16_t pad_rumble(')]
        recorder=quick[quick.index('struct Recorder {'):quick.index('\nvoid rec_flush()')]
        replay=quick[quick.index('struct Replay {'):quick.index('\nvoid replay_end(')]
        hook=quick[quick.index('void pads_hook('):quick.index('\nvoid frame_check()')]
        self.compile_run('''
#include "at1_input_events.hpp"
#include "desktop_pointer.hpp"
#include "ps2/at1_tail_trace.hpp"
'''+tracing+'''
namespace tail_trace=ps2::tail_trace;
namespace input_edge_trace=ps2::input_edge_trace;
#include <mutex>
#include <cstring>
#include <cassert>
#include <cstdio>
#include <map>
#include <vector>
#include <string>
#include <filesystem>
#include <thread>
namespace fs=std::filesystem;
std::uint64_t g_frames=1;
'''+pad+'''
PadSample observed[2];
namespace quick {
'''+recorder+replay+'''
void replay_end(int,const std::string&){assert(false);}
'''+hook+'''
}
bool replay_active(){return quick::g_rep.active;}
namespace iop::sio2 {
void set_buttons(int p,std::uint16_t v){observed[p].buttons=v;}
void set_axis(int p,int a,std::uint8_t v){observed[p].axes[a]=v;}
void set_pressure(int p,int b,std::uint8_t v){(b==8?observed[p].l2:observed[p].r2)=v;}
void set_connected(int p,bool v){observed[p].connected=v;}
}
'''+latch+setters+'''
int main(){
 using namespace at1::input;
 // A live edge queued before the first replay latch must not leak through.
 submit_native_input({Action::square,Edge::press,Source::desktop});
 submit_native_input({Action::skip_movie,Edge::press,Source::desktop});
 PadSample first,second;first.connected=second.connected=true;
 first.buttons=1u<<13;first.axes[0]=211;second.buttons=1u<<14;
 quick::g_rep.active=true;quick::g_rep.pads[1]={{0,first},{1,second}};
 latch_pads_now();auto frame=native_input_frame();assert(native_input_replaying());
 assert(!take_native_movie_skip());
 assert(frame.down[0]==bit(Action::confirm)&&frame.down[1]==bit(Action::cancel));
 assert(observed[0].buttons==first.buttons&&observed[0].axes[0]==211);
 // Producers consult only the locked replay flag, even from another thread.
 std::thread host([]{for(int n=0;n<1000;++n){
   submit_native_input({Action::square,Edge::press,Source::desktop});
   submit_native_input({Action::square,Edge::release,Source::desktop});
   set_pad_buttons(1u<<15,0);set_pad_axis(0,17,0);set_pad_pressure(8,12,0);
   set_pad_connected(0,false);revoke_native_input(Source::automation,0);
 }});host.join();
 // No entry means retain the recorded hold, not the current live snapshot.
 ++g_frames;latch_pads_now();frame=native_input_frame();
 assert(frame.count==0&&frame.down[0]==bit(Action::confirm)&&frame.down[1]==bit(Action::cancel));
 assert(observed[0].connected&&observed[0].buttons==first.buttons&&observed[0].axes[0]==211);
 second.connected=false;quick::g_rep.pads[3]={{1,second}};
 ++g_frames;latch_pads_now();frame=native_input_frame();
 assert(!frame.down[1]&&frame.released[1]==bit(Action::cancel)&&frame.down[0]==bit(Action::confirm));
 first.buttons=0;quick::g_rep.pads[4]={{0,first}};
 ++g_frames;latch_pads_now();frame=native_input_frame();
 assert(!frame.down[0]&&frame.released[0]==bit(Action::confirm));
 // Leaving replay starts neutral; ignored live events cannot be replayed later.
 quick::g_rep.active=false;++g_frames;latch_pads_now();assert(!native_input_replaying());
 assert(!native_input_frame().pressed[0]&&!observed[0].buttons&&observed[0].axes[0]==128);
 assert(!observed[0].connected); // physical disconnect during replay is retained
 set_pad_connected(0,true);
 submit_native_input({Action::square,Edge::press,Source::desktop});
 latch_pads_now();assert(native_input_frame().pressed[0]==bit(Action::square));
 std::puts("actual replay/native frame alignment PASS");
}
''')


if __name__=='__main__':unittest.main()

"""Ordered native input and the actual system frame adapter; no retail inputs."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class NativeInputEvents(unittest.TestCase):
    def compile_run(self,source):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)
            cpp=path/'events.cpp';cpp.write_text(source)
            exe=path/'events'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread',
                '-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

    def test_timeline(self):
        self.compile_run((ROOT/'tests/native_input_events.cpp').read_text())

    def test_actual_runtime_frame_adapter(self):
        code=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
        pad=code[code.index('struct PadSample {'):code.index('// the quick keys F5')]
        latch=code[code.index('std::mutex g_pad_lock;'):code.index('void time_frames()')]
        setters=code[code.index('void submit_native_input('):code.index('std::uint16_t pad_rumble(')]
        self.compile_run('''
#include "at1_input_events.hpp"
#include <mutex>
#include <cstring>
#include <cassert>
#include <cstdio>
'''+pad+'''
PadSample observed[2];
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
 submit_native_input({Action::confirm,Edge::press,Source::desktop});
 submit_native_input({Action::confirm,Edge::release,Source::desktop});
 latch_pads_now();assert(observed[0].buttons==(1u<<13));
 const auto frame=native_input_frame();assert(frame.count==2 && frame.released[0]==bit(Action::confirm));
 latch_pads_now();assert(!observed[0].buttons);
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
 reset_native_input();latch_pads_now();assert(observed[1].axes[0]==128);
 std::puts("actual runtime input latch PASS");
}
''')

    def test_canonical_header_matches_runtime(self):
        self.assertEqual((ROOT/'native/at1_input_events.hpp').read_bytes(),
            (ROOT/'upstream/runtime/runtime/include/at1_input_events.hpp').read_bytes())

if __name__=='__main__':unittest.main()

"""Verify actual capture bytes and failure reporting with synthetic PCM."""
import struct
import sys
import wave
from native_fixture_build import NativeProgram, run_native


def test_pcm_capture_success_and_short_write(tmp_path):
    source = tmp_path / 'pcm_capture.cpp'
    source.write_text(r'''
#include "ps2/pcm_capture.hpp"
#include <array>
#include <cassert>
#include <cstring>
#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#endif
int main(int argc,char **argv) {
    ps2::PcmCapture capture;
    std::array<std::int16_t,8> pcm{1,-2,3,-4,5,-6,7,-8};
#ifndef _WIN32
    if(argc==3) {
        std::signal(SIGXFSZ,SIG_IGN);
        rlimit limit{std::strcmp(argv[2],"header")==0 ? 8u : 50u, RLIM_INFINITY};
        rlimit previous{};
        assert(getrlimit(RLIMIT_FSIZE,&previous)==0);
        limit.rlim_max=previous.rlim_max;
        assert(setrlimit(RLIMIT_FSIZE,&limit)==0);
        if(limit.rlim_cur==8){assert(!capture.open(argv[1]));return 0;}
        assert(capture.open(argv[1]));
        capture.write(pcm.data(),4);
        assert(!capture.close());
        return 0;
    }
#endif
    assert(capture.open(argv[1]));
    capture.write(pcm.data(),4);
    assert(capture.close());
    assert(!capture.close());
}
''')
    program = NativeProgram((source,), ('upstream/runtime/runtime/include','native'), ('-O2',))
    exe = program.build(tmp_path / 'capture')
    ok = tmp_path / 'ok.wav'
    run_native(exe,ok)
    with wave.open(str(ok),'rb') as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate(),f.getnframes()) == (2,2,48000,4)
        assert f.readframes(4) == struct.pack('<8h',1,-2,3,-4,5,-6,7,-8)
    if sys.platform.startswith('linux'):
        for mode,limit in [('header',8),('payload',50)]:
            target = tmp_path / (mode+'.wav')
            run_native(exe,target,mode)
            assert target.stat().st_size <= limit

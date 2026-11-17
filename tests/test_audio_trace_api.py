"""Passive clock/trace consumers do not need guest CPU or replacement APIs."""
from pathlib import Path
import hashlib
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]

class TraceApi(unittest.TestCase):
    def test_moved_declarations_are_exact(self):
        header=(ROOT/'native/at1_audio_trace.hpp').read_text()
        start=header.index('inline constexpr std::size_t trace_capacity')
        declarations=header[start:-2]
        self.assertEqual(hashlib.sha256(declarations.encode()).hexdigest(),
                         '19836b98d8478ce01fdaef158f2afabb9c0f3b946d4ab36ce3e0da61b882a75d')
        legacy=(ROOT/'native/at1_native_music.hpp').read_text()
        self.assertIn('#include "at1_audio_trace.hpp"',legacy)
        self.assertNotIn('struct ClockSnapshot',legacy)
        self.assertIn('bool decode_adx_pair(Cpu &)',legacy)
        for name in ('at1_audio_trace.hpp','at1_native_music.hpp'):
            self.assertEqual((ROOT/'native'/name).read_bytes(),
                             (ROOT/'upstream/runtime/runtime/include'/name).read_bytes())

    def test_actual_clock_adapter_with_poisoned_guest_headers(self):
        with tempfile.TemporaryDirectory() as temp:
            temp=Path(temp);(temp/'ps2').mkdir()
            for name in ('ps2/cpu.hpp','at1_native_music.hpp','at1_audio_contract.hpp'):
                (temp/name).write_text('#error passive API must not import guest or replacement API\n')
            header=(ROOT/'native/at1_audio_trace.hpp').read_text()
            (temp/'at1_audio_trace.hpp').write_text(header)
            (temp/'api.cpp').write_text(r'''
#include "at1_audio_trace.hpp"
#include <type_traits>
using namespace ps2::at1_native_music;
static_assert(std::is_standard_layout_v<ClockSnapshot>);
static_assert(std::is_standard_layout_v<Event>);
static_assert(std::is_same_v<ClockProbe,ClockSnapshot (*)() noexcept>);
static_assert(std::is_same_v<decltype(&configure_trace),bool (*)(std::string_view,ClockProbe)>);
static_assert(std::is_same_v<decltype(&observe),void (*)(const ps2::Cpu&,std::uint32_t)>);
static_assert(trace_capacity==2048);
int main() { ClockSnapshot c{}; return c.pipe_valid || c.timeline_valid || c.adma_valid; }
''')
            exe=temp/'api'
            subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-I'+str(temp),
                            str(temp/'api.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True)
            window=(ROOT/'upstream/runtime/host/window.cpp').read_text()
            self.assertIn('#include "at1_audio_trace.hpp"',window)
            self.assertNotIn('#include "at1_native_music.hpp"',window)
            start=window.index('ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept {')
            (temp/'music_clock_window.inc').write_text(window[start:window.index('\nbool open_window(',start)])
            # Existing production adapter fixture covers null device, nominal
            # frame counters, flush discontinuity and concurrent callback stats.
            subprocess.run(['g++','-std=c++20','-O2','-pthread','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(temp),
                '-I'+str(ROOT/'upstream/runtime/host'),str(ROOT/'tests/native_music_clock_pipe.cpp'),
                str(ROOT/'upstream/runtime/host/stretch.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=30)

if __name__=='__main__':unittest.main()

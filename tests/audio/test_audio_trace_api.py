"""The production clock adapter reports complete snapshots during audio callbacks."""
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]

class TraceApi(unittest.TestCase):
    def test_actual_clock_adapter_reports_complete_snapshots(self):
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            exe = temp / 'clock'
            window=(ROOT/'upstream/runtime/host/window.cpp').read_text()
            start=window.index('ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept {')
            (temp/'music_clock_window.inc').write_text(window[start:window.index('\nbool open_window(',start)])
            # Existing production adapter fixture covers null device, nominal
            # frame counters, flush discontinuity and concurrent callback stats.
            subprocess.run(['g++','-std=c++20','-O2','-pthread','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(temp),
                '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/host'),str(ROOT/'tests/audio/native_music_clock_pipe.cpp'),
                str(ROOT/'upstream/runtime/host/stretch.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=30)

if __name__=='__main__':unittest.main()
